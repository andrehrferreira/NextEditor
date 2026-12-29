"""Checks what is left when the editor or the computer stops: the recorder, the report of a window that hangs or breaks, the look back at the
next start, and the cleaning of old reports.

Build first (zig build), then: python scripts/test.py reports
Nothing here makes the computer slow. The only thing that hangs is a hidden window of the test, and a text stands for the log of Windows.
"""
from datetime import datetime, timedelta
import os
import re
import subprocess
import sys
import time

from editor import (
    PROGRAM,
    FolderTest,
    command,
    connect,
    nexteditor,
    on_windows,
    play,
    wait_until,
)
from test_agent import AgentTest, say

SIZE = 2 << 20
# Invented, and put together here so that no program that looks for keys in a repository finds one.
WORD = "Kx7" + "Qm2Vz9Tr4Lp8Wd5Nc1"
SECRETS = {
    "token": ("api_token=" + "a" + WORD, "a" + WORD),
    "github": ("clone gh" + "p_b" + WORD, "b" + WORD),
    "header": ("curl -H 'Authorization: Bearer c" + WORD + "'", "c" + WORD),
    "address": ("https://anna:blue-d42@example.com/x.git", "blue-d42"),
    "passphrase": ("--passphrase green-e42 key", "green-e42"),
    "password": ("PASSWORD='two words f42' run", "two words f42"),
}


def link_to(folder, place):
    if os.name == "nt":
        import _winapi
        _winapi.CreateJunction(str(folder), str(place))
    else:
        place.symlink_to(folder)


def unlink(place):
    place.rmdir() if os.name == "nt" else place.unlink()


def text_of(time_):
    return time_.strftime("%Y-%m-%d %H:%M:%S.") + f"{time_.microsecond // 1000:03}"


class ReportTest(FolderTest):
    """With what is the same for all of them."""
    HANGS = "hang 30", 'until "nothing"'  # and then the window stays open

    def setUp(self):
        super().setUp()
        self.reports = self.store / "reports"
        self.crashes, self.recorder = self.reports / "crashes", self.reports / "recorder"

    def recorders(self):
        return sorted(self.recorder.glob("window_*.txt"))

    def recorded(self, kind=""):
        """Lines of the recorder of a window that is open."""
        return [line for file in self.recorders() for line in file.read_text(encoding="utf-8").splitlines() if line[25:].startswith(kind)]

    def made(self):
        return sorted(self.crashes.glob("*")) if self.crashes.exists() else []

    def only_report(self):
        made = self.made()
        self.assertEqual(len(made), 1, made)
        return made[0], (made[0] / "crash.txt").read_text(encoding="utf-8")

    def lost(self, process, last, *lines, minutes=8):
        """The file of a window that did not close, whose last line is of this time."""
        first = last - timedelta(minutes=minutes)
        own = [f"{text_of(first)}  opens   NextEditor, process {process}, C:/Work/Game", *(f"{text_of(at)}  {line}" for at, line in lines),
               f"{text_of(last)}  pc      cpu 12%, memory 40% of 64 GB, promised 30%, 300 programs; most: game.exe 77 3% 1.0 GB"]
        # As the ring leaves it: the newest lines are at the start, and the end of an old one is after them.
        text = "\n".join([*own[2:], "half of an old line", *own[:2]])
        self.recorder.mkdir(parents=True, exist_ok=True)
        file = self.recorder / f"window_{first:%Y-%m-%d_%H-%M-%S}_{process}.txt"
        file.write_text(text + "\n" * 1000, encoding="utf-8", newline="\n")
        return file

    def hang(self, line):
        """Holds the window for a moment, waits until its report is whole and gives the window, which goes on."""
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        wait_until(lambda: any((folder / "editor.log").exists() for folder in self.made()), 120, "the report never came")
        editor = connect(process.pid, self)
        wait_until(lambda: any("did not answer for" in message for message in editor.call("log")["messages"]), 30, "the window did not say that it hung")
        return editor

    def windows_log(self, *events):
        file = self.place / "windows.txt"
        file.write_text("".join(f"{text_of(at)}\t{source}\t{number}\t{text}\n" for at, source, number, text in events), encoding="utf-8")
        return "--windows-log", str(file)

    def look_back(self, *extra):
        """Opens the editor until it looked back, and gives its state."""
        return self.play_remembering('until "lookedBack":true', "state", extra=extra)[-1]


class CheckTest(ReportTest):
    def test_one_without_a_store_says_nothing_of_another(self):
        """Checks run side by side, and some of them are ended on purpose."""
        ended = subprocess.Popen(command("wait 1000000", folder=self.folder), stdout=subprocess.DEVNULL)
        self.addCleanup(ended.wait)
        self.addCleanup(ended.kill)
        connect(ended.pid, self)
        ended.kill()
        ended.wait()
        state = play("wait 60", "state", folder=self.folder)[0]
        self.assertNotIn("ended without closing", state["log"] or "")
        self.assertEqual(list((PROGRAM.parent / "reports-of-checks").glob(f"recorder/*_{ended.pid}.txt")), [])


@on_windows
class RecorderTest(ReportTest):
    """The file that a window writes for the case that all stops."""

    def test_it_is_there_while_the_window_is_open_and_gone_after_it_closes(self):
        editor = self.start()
        lines = wait_until(lambda: self.recorded("pc"), 20, "it wrote nothing about the computer")
        self.assertRegex(lines[0], r"^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}  pc      cpu \d+%, memory \d+% of \d+ GB, promised \d+%, \d+ programs.*; most: ")
        self.assertEqual(len(self.recorders()), 1)
        self.assertEqual(self.recorders()[0].stat().st_size, SIZE)
        self.assertIn(self.folder.as_posix(), self.recorded("opens")[0])
        wait_until(lambda: len(self.recorded("pc")) >= 2, 20, "the second line never came")
        editor.call("close")
        wait_until(lambda: not self.recorders(), 20, "its file stayed")
        self.assertEqual(self.made(), [])


@on_windows
class CommandTest(ReportTest, AgentTest):
    """What the agents run, in the recorder."""

    def start_agent(self, *extra):
        return self.start(*(each for each in self.options(*extra) if each not in ("--settings", str(self.store))))

    def test_commands_are_there_without_their_secrets_and_the_question_is_not(self):
        words, secret = SECRETS["token"]
        self.write("t", f"program nothing.py --{words}|wait")
        process = subprocess.Popen(command("wait 20", "run agent.focus", *say("do t"), 'until "nothing"', folder=self.folder, extra=self.options()), stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        starts = wait_until(lambda: [line for line in self.recorded("starts") if "nothing.py" in line], 40, "the command is not there")
        self.assertIn("***", starts[0])
        number = re.search(r"starts  (\d+) of \d+: ", starts[0])[1]
        wait_until(lambda: [line for line in self.recorded("ends") if line[25:].split()[1] == number], 30, "its end is not there")
        self.assertTrue([line for line in self.recorded("starts") if line.endswith("an agent")])
        self.assertFalse([line for line in self.recorded("starts") if "conhost.exe" in line])
        whole = self.recorders()[0].read_text(encoding="utf-8")
        self.assertNotIn(secret, whole)
        self.assertNotIn("do t", whole)

    def test_nothing_is_tried_while_no_agent_works(self):
        self.start("--try-every", "1")
        wait_until(lambda: len(self.recorded("pc")) >= 3, 30, "the lines never came")
        self.assertEqual(self.recorded("probe"), [])

    def test_windows_and_bash_are_tried_while_an_agent_works(self):
        self.write("t", "wait")
        process = subprocess.Popen(command("wait 20", "run agent.focus", *say("do t"), 'until "nothing"', folder=self.folder, extra=self.options("--try-every", "1")), stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        tried = wait_until(lambda: self.recorded("probe") if len(self.recorded("probe")) >= 2 else None, 40, "nothing was tried")
        self.assertRegex(tried[0], r"probe   Windows answers in \d+\.\d\d s")
        self.assertRegex(tried[1], r"probe   Git Bash (answers in \d+\.\d\d s|is not here)")


@on_windows
class HangTest(ReportTest):
    """A window that does not answer, which is only held for some seconds."""

    def test_report_is_written_while_it_hangs_and_the_window_goes_on(self):
        editor = self.hang(command("wait 20", *self.HANGS, folder=self.folder, extra=["--settings", str(self.store)]))
        folder, text = self.only_report()
        self.assertIn("What:    The window stopped answering for 10 s\n", text)
        self.assertRegex(text, r"Where:   next::HangOnPurpose  \(crash_report.cpp:\d+\)")
        self.assertRegex(text, r"\nVersion: \d+\.\d+\.\d+\n")
        self.assertRegex(text, r"The thread of the window, \d+, calls from the last one to the first\n")
        self.assertRegex(text, r"\nThread \d+, calls")
        self.assertRegex(text, r"\nPrograms that run, \d+ .*\n(  .+ +\d+ +\d+\.\d\d s +\d+ MB +\d+.*\n)+")
        self.assertIn("the window does not answer", text)
        self.assertIn("\nEnd of the log\n", text)
        self.assertEqual((folder / "crash.dmp").read_bytes()[:4], b"MDMP")
        wait_until(lambda: self.recorded("back"), 20, "the recorder did not say that it is back")  # a thread of its own writes the lines
        editor.call("close")
        wait_until(lambda: not self.recorders(), 20, "its file stayed")

    def test_what_the_recorder_gets_while_the_report_is_written_is_in_it(self):
        """The window writes that it hangs on another thread, and on a full computer only after the report began."""
        line = "stops   the window does not answer"
        logs = self.reports / "logs"
        logs.mkdir(parents=True)
        (logs / "editor_x.log").write_text("the log\n", encoding="utf-8")

        def is_in_time():
            """If the line was written before the report read the recorder again. A computer that is too slow for it says nothing."""
            hung = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)
            for close in (hung.stdin.close, hung.wait, hung.kill):
                self.addCleanup(close)
            recorder = self.lost(hung.pid, datetime.now())
            before = set(self.made())
            report = subprocess.Popen([str(PROGRAM), "--hang-report", f"{hung.pid} 1 10", "--log", str(logs / "editor_x.log")])
            self.addCleanup(report.wait)
            self.addCleanup(report.kill)
            [folder] = wait_until(lambda: [each for each in set(self.made()) - before if (each / "crash.txt").exists()], 60, "the report never began")
            recorder.write_text(recorder.read_text(encoding="utf-8").rstrip("\n") + f"\n{text_of(datetime.now())}  {line}\n", encoding="utf-8", newline="\n")
            early = "the calls were not read" in (folder / "crash.txt").read_text(encoding="utf-8")
            self.assertEqual(report.wait(60), 0)
            text = (folder / "crash.txt").read_text(encoding="utf-8")
            self.assertNotIn("the calls were not read", text)
            if early:
                self.assertIn(line, text)
            return early

        self.assertTrue(any(is_in_time() for _ in range(5)), "the line was never written in time")

    def test_one_that_is_ended_is_told_at_the_next_start(self):
        process = subprocess.Popen(command("wait 20", "hang 100", folder=self.folder, extra=["--settings", str(self.store)]), stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        wait_until(lambda: any((folder / "editor.log").exists() for folder in self.made()), 60, "the report never came")
        began = time.monotonic()
        with self.assertRaisesRegex(nexteditor.EditorError, "No editor has"):  # the other windows are found while it hangs
            nexteditor.connect(self.place / "nowhere")
        self.assertLess(time.monotonic() - began, 2 * nexteditor.ANSWERS_IN)
        process.kill()
        process.wait()
        self.assertIn("HangOnPurpose", self.look_back()["crashReport"])
        self.only_report()
        self.assertIsNone(self.look_back()["crashReport"])


class SecretTest(ReportTest):
    """No file of the reports has what looks like a key."""

    def assert_hidden(self):
        files = [file for file in self.reports.rglob("*") if file.is_file()]
        self.assertTrue({"crash.txt", "editor.log", *(["crash.dmp"] if os.name == "nt" else [])} <= {file.name for file in files})
        for file in files:
            data = file.read_bytes()
            for name, (_, secret) in SECRETS.items():
                for letters in ("utf-8", "utf-16-le"):
                    self.assertNotIn(secret.encode(letters), data, f"{name} is in {file.name} as {letters}")

    def give(self):
        """In the log, on the line of the program, in a file on the screen and in the box where the person types."""
        self.write("keys.txt", "\n".join(words for words, _ in SECRETS.values()))
        options = [part for words, _ in SECRETS.values() for part in ("--set", words)]
        steps = ("open keys.txt", "wait 20", "key ctrl+shift+f", "type " + SECRETS["token"][0], "wait 10")
        return command("wait 20", *steps, folder=self.folder, extra=["--settings", str(self.store), *options])

    def test_a_crash(self):
        self.assertNotEqual(subprocess.run([*self.give(), "--step", "break memory"], stdout=subprocess.DEVNULL, timeout=60, check=False).returncode, 0)
        self.assert_hidden()
        log = (self.only_report()[0] / "editor.log").read_text(encoding="utf-8")
        self.assertEqual(log.count("was not understood"), len(SECRETS))
        self.assertGreaterEqual(log.count("***"), len(SECRETS))

    @on_windows  # nothing looks after the window on Linux yet
    def test_a_window_that_hangs(self):
        self.hang([*self.give(), *(part for step in self.HANGS for part in ("--step", step))])
        self.assert_hidden()

    def test_what_is_no_secret_stays(self):
        words = ("max_tokens=4096", "commit=0f3c9a1b2d4e5f60718293a4b5c6d7e8f9012345", "session=6d1f2c3b-0a1b-4c2d-8e3f-5a6b7c8d9e0f")
        self.play_remembering("wait 5", extra=[part for each in words for part in ("--set", each)])
        log = next((self.reports / "logs").glob("editor_*.log")).read_text(encoding="utf-8")
        for each in words:
            self.assertIn(each, log)


@on_windows
class LookBackTest(ReportTest):
    """What the next start says about windows that did not close."""
    LAST = datetime(2026, 1, 15, 14, 30, 0)

    def at(self, **shift):
        return self.LAST + timedelta(**shift)

    def test_a_computer_that_went_off_is_one_report_with_facts_apart_from_guesses(self):
        self.lost(4321, self.at(seconds=-3), (self.at(minutes=-2), "starts  900 an agent"), (self.at(minutes=-2), "starts  901 of 900: zig build"), (self.at(minutes=-1), "starts  902 of 900: git status"), (self.at(seconds=-50), "ends    902 code 0 after 0.1 s"))
        self.lost(4400, self.LAST, (self.at(seconds=-20), "late    this line comes 9.0 s too late"))
        off = "The previous shutdown was unexpected"
        state = self.look_back(*self.windows_log((self.at(hours=-3), "nvlddmkm", 153, "too old"), (self.at(minutes=-4), "nvlddmkm", 153, "Reset of the card"), (self.at(minutes=5), "Microsoft-Windows-Kernel-Power", 41, "Restarted without a clean shutdown"),
                                                 (self.at(minutes=6), "EventLog", 6008, off)))
        self.assertIsNotNone(state["crashReport"])
        folder, text = self.only_report()
        self.assertEqual(folder.name, "2026-01-15_14-30-00_4400")
        self.assertIn("What:    The computer went off, or started again, without closing Windows\n", text)
        self.assertIn("When:    2026-01-15 14:30:00, the last sign of life\nRunning: 2 windows of the editor, 1 agent, 1 command\n", text)
        facts, guesses = text.split("\nFacts: ")[1].split("\nGuesses: ")
        guesses = guesses.split("\n---")[0]
        self.assertIn("nvlddmkm 153  Reset of the card", facts)
        self.assertIn("Microsoft-Windows-Kernel-Power 41", facts)
        self.assertIn(off, facts)
        self.assertNotIn("too old", text)
        self.assertIn("graphics card had a problem (1 event in the hour before)", guesses)
        self.assertIn("stood still in part before the end: the recorder ran late.", guesses)
        self.assertIn("look the same here", guesses)
        commands = text.split("Commands that did not end\n")[1].split("\n\n")[0]
        self.assertIn("901 of 900: zig build", commands)
        self.assertNotIn("902", commands)
        self.assertEqual({file.name for file in folder.iterdir()}, {"crash.txt", "editor.log", "recorder_4321.txt", "recorder_4400.txt"})
        self.assertNotIn("half of an old line", text)
        self.assertEqual(self.recorders(), [])
        self.assertIsNone(self.look_back()["crashReport"], "it is told only once")

    def test_a_shutdown_of_windows_is_no_crash(self):
        self.lost(4321, self.LAST)
        state = self.look_back(*self.windows_log((self.at(seconds=1), "User32", 1074, "Restart by an update"), (self.at(seconds=5), "EventLog", 6006, "The log ended")))
        self.assertIsNone(state["crashReport"])
        self.assertEqual((self.made(), self.recorders()), ([], []))

    def test_a_sign_off_without_an_event_is_no_crash_either(self):
        self.lost(4321, self.LAST, (self.LAST, "closes  Windows ends"))
        file = self.recorders()[0]
        file.write_text(f"{text_of(self.at(minutes=-1))}  opens   x\n{text_of(self.LAST)}  closes  Windows ends\n", encoding="utf-8")
        self.look_back()
        self.assertEqual((self.made(), self.recorders()), ([], []))

    def test_a_window_that_broke_without_its_report(self):
        self.lost(4321, self.LAST)
        state = self.look_back(*self.windows_log((self.at(seconds=2), "Application Error", 1000, "Faulting application name: nexteditor.exe, process id: 0x10E1")))
        self.assertIn("nexteditor.exe", state["crashReport"])
        self.assertIn("The editor broke, and could not write its own report", self.only_report()[1])

    def test_a_window_that_another_program_ended_does_not_bother_the_person(self):
        process = subprocess.Popen(command(folder=self.folder, extra=["--settings", str(self.store)]), stdout=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        connect(process.pid, self)
        wait_until(lambda: self.recorded("pc"), 20, "it wrote nothing")
        other = self.start()
        time.sleep(2)  # the second one looks back while the first is open
        self.assertEqual((self.made(), len(self.recorders())), ([], 2))
        other.call("close")
        process.kill()
        process.wait()
        self.assertIsNone(self.look_back()["crashReport"])
        folder, text = self.only_report()
        self.assertTrue(folder.name.endswith(f"_{process.pid}"))
        self.assertIn("something ended its process", text)

    def test_notice_opens_and_agents_can_read_the_report(self):
        self.lost(4321, self.LAST)
        log = self.windows_log((self.at(minutes=5), "Microsoft-Windows-Kernel-Power", 41, "Restarted"))
        shown, closed = self.play_remembering("see Open the report", "state", "key escape", "wait 5", "state", extra=log)
        self.assertIsNotNone(shown["crashReport"])
        self.assertIsNone(closed["crashReport"])
        editor = self.start()
        listed = editor.call("reports")["reports"]
        self.assertEqual([each["name"] for each in listed], ["2026-01-15_14-30-00_4321"])
        self.assertIn("Guesses", editor.call("reports", name=listed[0]["name"])["text"])
        with self.assertRaisesRegex(nexteditor.EditorError, "There is no report"):
            editor.call("reports", name="../logs")
        self.assertIn("Show the Reports", [each["title"] for each in editor.call("commands")])


class CleaningTest(ReportTest):
    """Deletes old reports of the editor, and nothing else."""

    def report(self, day, process=7, **files):
        folder = self.crashes / f"2026-01-{day:02}_10-00-00_{process}"
        folder.mkdir(parents=True)
        for name, data in {"crash.txt": "What:    x\nWhere:   y\n", **{name.replace("_dot_", "."): data for name, data in files.items()}}.items():
            (folder / name).write_text(data, encoding="utf-8")
        return folder

    def test_the_newest_20_stay(self):
        folders = [self.report(day, crash_dot_dmp="d", editor_dot_log="l", recorder_7_dot_txt="r") for day in range(1, 24)]
        self.look_back()
        self.assertEqual(self.made(), folders[3:])

    def test_more_than_200_mb_do_not_stay(self):
        folders = [self.report(day) for day in (1, 2, 3)]
        for folder in folders[:2]:
            with (folder / "crash.dmp").open("wb") as file:
                file.truncate(120 << 20)
        self.look_back()
        self.assertEqual(self.made(), folders[1:])

    def test_the_newest_stays_however_big(self):
        folder = self.report(1)
        with (folder / "crash.dmp").open("wb") as file:
            file.truncate(210 << 20)
        self.look_back()
        self.assertEqual(self.made(), [folder])

    def test_what_is_not_exactly_a_report_stays(self):
        for day in range(2, 24):
            self.report(day)
        foreign = self.report(1, 1, notes_dot_txt="mine")
        nested = self.report(1, 2)
        (nested / "more").mkdir()
        looks = self.report(1, 3, recorder_x_dot_txt="mine")
        named = [self.crashes / name for name in ("2026-01-01_10-00-00", "2026-01-01_10-00-00_7 copy", "x2026-01-01_10-00-00_7", "2026-01-01_10-00-00_a7", "2026-1-01_10-00-00_7", "mine")]
        for folder in named:
            folder.mkdir()
            (folder / "crash.txt").write_text("mine", encoding="utf-8")
        file = self.crashes / "2026-01-01_10-00-00_9"
        file.write_text("a file with the name of a report", encoding="utf-8")
        beside = self.reports / "2026-01-01_10-00-00_8"
        beside.mkdir()
        (beside / "crash.txt").write_text("not in crashes", encoding="utf-8")
        self.look_back()
        for left in (foreign / "notes.txt", foreign / "crash.txt", nested / "more", nested / "crash.txt", looks / "crash.txt", *(folder / "crash.txt" for folder in named), file, beside / "crash.txt"):
            self.assertTrue(left.exists(), left)
        self.assertEqual([folder.name for folder in self.made() if folder.name.endswith("_7") and folder not in named], [f"2026-01-{day:02}_10-00-00_7" for day in range(4, 24)])

    def test_a_link_is_never_followed(self):
        outside = self.place / "outside"
        outside.mkdir()
        (outside / "crash.txt").write_text("mine", encoding="utf-8")
        for day in range(2, 24):
            self.report(day)
        link = self.crashes / "2026-01-01_10-00-00_7"
        link_to(outside, link)
        inside = self.report(1, 8)
        (inside / "crash.txt").unlink()
        link_to(outside, inside / "crash.txt")
        self.addCleanup(lambda: [unlink(each) for each in (link, inside / "crash.txt")])  # the links, before the folder of the test goes away
        self.look_back()
        self.assertEqual((outside / "crash.txt").read_text(encoding="utf-8"), "mine")
        self.assertTrue(link.exists() and (inside / "crash.txt").exists())

    def test_a_folder_of_reports_that_is_a_link_stays_as_it_is(self):
        outside = self.place / "outside"
        self.reports.mkdir(parents=True)
        outside.mkdir()
        link_to(outside, self.crashes)
        self.addCleanup(unlink, self.crashes)
        folders = [self.report(day) for day in range(1, 24)]
        self.look_back()
        self.assertTrue(all((folder / "crash.txt").exists() for folder in folders))
