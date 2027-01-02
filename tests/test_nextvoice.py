"""The program that hears the name and writes the sentence after it (docs/specs/assistant.md, part Voice). No microphone is opened and no sound
is played: what it hears is a file, and what it says goes to a file or to nobody.

HeardTest and OrdersTest use tests/fake_sherpa.cpp for its library, where a word is a tone. RealTest has the true library and models and the voices of
Windows. They are 515 MB and not in the repository, so it is skipped without them: NEXTVOICE_FILES names their folder.
"""
import json
import math
import os
from pathlib import Path
import queue
import random
import shutil
import struct
import subprocess
import sys
import threading
import time
import unittest
import wave
import winreg

from editor import FOLDERS, PROGRAM, ROOT, FolderTest, remove

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

VOICE = PROGRAM.with_name("nextvoice.exe")
TRUE_FILES = Path(os.environ.get("NEXTVOICE_FILES", ROOT / "zig-out/voice/files"))
MODELS = ["silence/silero_vad.onnx", "text/encoder.int8.onnx", "text/encoder.int8.weights", "text/decoder.int8.onnx", "text/joiner.int8.onnx", "text/tokens.txt", "text/ort.config"]
LIBRARY = ["library/onnxruntime.dll", "library/sherpa-onnx-c-api.dll"]
FLAGS = ["-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-shared", "-isystem", "thirdparty/sherpa-onnx"]
BUILT = FOLDERS / f"nextvoice-{os.getpid()}"  # each class has a process of its own
RATE, LOWEST, STEP = 16000, 200, 50  # the tones of tests/fake_sherpa.cpp
WORDS = ["Jarvis,", "como", "está", "o", "site?", "Javes", "Джарвис", "djarvis", "Ei", "jarras", "Jarbas", "Java", "jardins", "já", "vi", "falei", "para", "tudo"]


def silence(seconds):
    return [0.0] * int(seconds * RATE)


def spoken(*words):
    """Each word takes 0.3 s with the pause after it."""
    sound = []
    for word in words:
        pitch = LOWEST + STEP * WORDS.index(word)
        sound += [0.5 * math.sin(2 * math.pi * pitch * i / RATE) for i in range(int(0.25 * RATE))] + silence(0.05)
    return sound


def write(file, sound):
    with wave.open(str(file), "wb") as out:
        out.setparams((1, 2, RATE, 0, "NONE", ""))
        out.writeframes(struct.pack(f"<{len(sound)}h", *(int(max(-1, min(1, each)) * 32767) for each in sound)))


def read(file):
    with wave.open(str(file), "rb") as sound:
        return [each / 32768 for each in struct.unpack(f"<{sound.getnframes()}h", sound.readframes(sound.getnframes()))]


def words_of(text):
    return "".join(each if each.isalnum() else " " for each in text.lower()).split()


class VoiceTest(FolderTest):
    """`self.files` is the folder that the host downloaded."""

    def voice(self, sound, *extra):
        if not isinstance(sound, Path):
            write(self.folder / "sound.wav", sound)
            sound = self.folder / "sound.wav"
        line = [str(VOICE), "--files", str(self.files), "--sound", str(sound), *map(str, extra)]
        process = subprocess.Popen(line, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.addCleanup(process.stdout.close)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        self.addCleanup(process.stdin.close)
        return process

    def hear(self, sound, *extra):
        """All that it told about a whole file, faster than the clock."""
        process = self.voice(sound, "--fast", *extra)
        told = [json.loads(line) for line in process.stdout]
        self.assertEqual(process.wait(30), 0, told)
        return told

    def texts(self, told):
        return [each["heard"]["text"] for each in told if "heard" in each]

    def states(self, told):
        return [each["state"] for each in told if "state" in each]


class Talk:
    """One that runs by the clock, as with a microphone."""

    def __init__(self, process):
        self.process, self.lines, self.told = process, queue.Queue(), []
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.process.stdout:
            self.lines.put(json.loads(line))
        self.lines.put(None)

    def say(self, *orders):
        for order in orders:
            self.process.stdin.write((order if isinstance(order, str) else json.dumps(order)) + "\n")
        self.process.stdin.flush()

    def until(self, wanted, seconds=30):
        """Reads until a line has this in it, such as {"spoke": 1} or "heard"."""
        give_up = time.monotonic() + seconds
        while True:
            try:
                line = self.lines.get(timeout=max(0, give_up - time.monotonic()))
            except queue.Empty:
                raise AssertionError(f"{wanted} never came: {self.told}") from None
            if line is None:
                raise AssertionError(f"it ended before {wanted}: {self.told}")
            self.told.append(line)
            if line == wanted or (isinstance(wanted, str) and wanted in line):
                return line


class FakeTest(VoiceTest):
    """With the stand-in of the library."""

    @classmethod
    def setUpClass(cls):
        BUILT.mkdir(parents=True, exist_ok=True)
        cls.addClassCleanup(remove, BUILT)
        subprocess.run([find_zig(), "c++", *FLAGS, "tests/fake_sherpa.cpp", "-o", BUILT / "fake.dll"], cwd=ROOT, check=True)

    def setUp(self):
        super().setUp()
        self.files = self.folder / "vóz"
        for name in MODELS:
            self.write(f"vóz/{name}", "model")
        self.write("vóz/text/tokens.txt", "\n".join(WORDS) + "\n")
        (self.files / "library").mkdir()
        for name in LIBRARY:
            shutil.copyfile(BUILT / "fake.dll", self.files / name)


class HeardTest(FakeTest):
    def test_what_is_said_after_the_name(self):
        told = self.hear(silence(1) + spoken("Jarvis,", "como", "está", "o", "site?") + silence(2) + spoken("Ei", "Jarvis,", "para", "tudo") + silence(2))
        self.assertEqual(self.texts(told), ["como está o site?", "para tudo"])
        self.assertEqual(self.states(told), ["loading", "listening", "hearing", "listening", "hearing", "listening"])
        first = next(each["heard"] for each in told if "heard" in each)
        self.assertEqual((set(first), first["confidence"]), ({"text", "confidence", "ms"}, 0.9))
        self.assertTrue(800 <= first["ms"] < 5000, first)

    def test_what_is_not_for_it_is_told_to_nobody(self):
        near = [spoken(*words) + silence(1.5) for words in (("falei", "o", "Jarvis,", "para", "tudo"), ("jarras", "para", "tudo"), ("Jarbas", "está"), ("Java",), ("jardins", "para"), ("já", "vi", "tudo"))]
        told = self.hear(silence(1) + sum(near, []) + silence(1))
        self.assertEqual(told, [{"state": "loading"}, {"state": "listening"}])
        self.assertEqual(sorted(each.name for each in self.folder.iterdir()), ["sound.wav", "vóz"])

    def test_silence_needs_no_model(self):
        self.assertEqual(self.hear(silence(30)), [{"state": "loading"}, {"state": "listening"}])
        self.assertFalse((self.files / "text/notes.txt").exists())

    def test_names_that_sound_the_same(self):
        for name in ("Javes", "Джарвис", "djarvis"):
            with self.subTest(name):
                self.assertEqual(self.texts(self.hear(silence(1) + spoken(name, "para", "tudo") + silence(1))), ["para tudo"])

    def test_another_name(self):
        sound = silence(1) + spoken("Jarbas", "para") + silence(1.5) + spoken("Jarvis,", "tudo") + silence(1)
        self.assertEqual(self.texts(self.hear(sound, "--name", "Jarbas")), ["para"])

    def test_words_that_come_after_the_name_alone(self):
        for pause, heard in ((3, ["para tudo"]), (7, [])):
            with self.subTest(pause):
                told = self.hear(silence(1) + spoken("Jarvis,") + silence(pause) + spoken("para", "tudo") + silence(1))
                self.assertEqual((self.texts(told), self.states(told)[2:]), (heard, ["hearing", "listening"]))

    def test_a_name_that_is_said_again(self):
        self.assertEqual(self.texts(self.hear(silence(1) + spoken("Jarvis,") + silence(2) + spoken("Jarvis,", "para", "tudo") + silence(1))), ["para tudo"])

    def test_a_pause_in_the_sentence(self):
        """Its text was made already when the person went on."""
        told = self.hear(silence(1) + spoken("Jarvis,", "como") + silence(0.5) + spoken("está") + silence(0.5) + spoken("o", "site?") + silence(1))
        self.assertEqual(self.texts(told), ["como está o site?"])

    def test_a_sentence_of_more_than_30_seconds(self):
        """It is cut there, and the rest has no name."""
        told = self.hear(silence(1) + spoken("Jarvis,", *["tudo"] * 130) + silence(1))
        [text] = self.texts(told)
        self.assertTrue(85 < len(text.split()) < 101 and set(text.split()) == {"tudo"}, text)


class OrdersTest(FakeTest):
    def start(self, sound, *extra):
        talk = Talk(self.voice(sound, *extra))
        talk.until({"state": "listening"})
        return talk

    def test_it_says_one_after_the_other(self):
        talk = self.start(silence(1), "--speech", self.folder)
        talk.say("no JSON", "[1]", {"say": 3}, {"say": {"id": "x", "text": "a"}}, {"say": {"id": 7, "text": "Está pronto."}}, {"say": {"id": 8, "text": "<silence msec='9000'/>"}})
        talk.until({"spoke": 7})
        talk.until({"spoke": 8})
        self.assertTrue((self.folder / "1.wav").exists() and (self.folder / "2.wav").exists())

    def test_hush_ends_all(self):
        talk = self.start(silence(1))
        talk.say(*({"say": {"id": each, "text": "Uma frase comprida que leva muitos segundos até chegar ao fim dela, e ainda mais um pouco. " * 4}} for each in (1, 2, 3)))
        time.sleep(1)
        began = time.monotonic()
        talk.say({"hush": True})
        spoke = {talk.until("spoke")["spoke"] for _ in range(3)}
        self.assertEqual(spoke, {1, 2, 3})
        self.assertLess(time.monotonic() - began, 5)

    def test_the_name_stops_it(self):
        """What it says itself has no name, and the person speaks at the same time."""
        talk = self.start(silence(5) + spoken("Jarvis,", "para", "tudo") + silence(1))
        talk.say({"say": {"id": 1, "text": "Uma frase comprida que leva muitos segundos até chegar ao fim dela, e ainda mais um pouco. " * 6}})
        self.assertEqual(talk.until("heard")["heard"]["text"], "para tudo")
        self.assertIn({"spoke": 1}, talk.told)

    def test_it_ends_with_its_stdin(self):
        talk = self.start(silence(1))
        talk.process.stdin.close()
        self.assertEqual(talk.process.wait(5), 0)

    def test_the_model_leaves_the_memory(self):
        talk = self.start(silence(0.5) + spoken("Jarvis,", "para") + silence(4) + spoken("Jarvis,", "tudo") + silence(1), "--rest", 1)
        self.assertEqual([talk.until("heard")["heard"]["text"] for _ in range(2)], ["para", "tudo"])
        self.assertEqual((self.files / "text/notes.txt").read_text().split(), ["in", "out", "in"])

    def ends_with(self, problem, *extra, sound=None):
        process = self.voice(silence(1) if sound is None else sound, *extra)
        told = [json.loads(line) for line in process.stdout]
        self.assertEqual((told[0], told[-1], process.wait(10)), ({"state": "loading"}, {"problem": problem}, 1))

    def test_a_file_that_is_missing(self):
        for name in [*LIBRARY, *MODELS]:
            with self.subTest(name):
                file = self.files / name
                file.rename(file.with_name("away"))
                self.ends_with(f"A file of the voice is missing: {name}. Download the voice again.")
                file.with_name("away").rename(file)

    def test_a_library_that_is_another(self):
        shutil.copyfile(Path(os.environ["SystemRoot"]) / "System32/version.dll", self.files / LIBRARY[1])
        self.ends_with("The library of the voice is not the one that this editor knows. Download the voice again.")
        (self.files / LIBRARY[1]).write_bytes(b"no library")
        self.ends_with("The library of the voice cannot be loaded: sherpa-onnx-c-api.dll, error 193")

    def test_models_that_cannot_be_read(self):
        (self.files / "text/tokens.txt").write_bytes(b"")
        self.ends_with("The model that writes the text cannot be read. Download the voice again.", sound=silence(0.5) + spoken("Jarvis,") + silence(1))
        (self.files / MODELS[0]).write_bytes(b"")
        self.ends_with("The model that tells speech from silence cannot be read. Download the voice again.")

    def test_a_name_without_letters_and_a_sound_that_is_none(self):
        self.ends_with('The name "!?" cannot be heard. Choose one with letters.', "--name", "!?")
        self.ends_with("The file for --sound is not 16 bits, one channel and 16 kHz.", sound=self.write("no.wav", "no sound"))


def missing_for_real():
    """Why the true library cannot be tried here, or nothing."""
    if away := [name for name in [*LIBRARY, *MODELS] if not (TRUE_FILES / name).exists()]:
        return f"the 515 MB of the voice are not here: {TRUE_FILES / away[0]}"
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Speech_OneCore\Voices\Tokens") as voices:
        names = [winreg.EnumKey(voices, each) for each in range(winreg.QueryInfoKey(voices)[0])]
    return None if any("ptBR" in name for name in names) else "Windows has no voice that speaks Portuguese of Brazil"


@unittest.skipIf(missing_for_real(), missing_for_real())
class RealTest(VoiceTest):
    files = TRUE_FILES

    def made(self, *texts):
        """The sound of these sentences."""
        made = self.folder / "made"
        made.mkdir(exist_ok=True)
        talk = Talk(self.voice(silence(0.1), "--speech", made, "--voice", "Microsoft Maria"))
        talk.say(*({"say": {"id": each, "text": text}} for each, text in enumerate(texts, 1)))
        talk.until({"spoke": len(texts)}, 60)
        talk.process.stdin.close()
        talk.process.wait(10)
        return [read(made / f"{each}.wav") for each in range(1, len(texts) + 1)]

    def test_what_it_hears(self):
        call, talk, near, alone, rest = self.made("Jarvis, manda o site rodar os testes.", "Ontem eu falei com o Jarvis sobre isso e ele riu.", "As jarras estão no armário.", "Jarvis!", "Abre o projeto do jogo.")
        chance = random.Random(1)
        noise = [chance.uniform(-0.1, 0.1) for _ in range(4 * RATE)]
        sound = silence(1) + call + silence(2) + talk + silence(2) + noise + silence(1) + near + silence(2) + alone + silence(0.5) + rest + silence(2)
        told = self.hear(sound)
        self.assertEqual([words_of(each) for each in self.texts(told)], ["manda o site rodar os testes".split(), "abre o projeto do jogo".split()])
        self.assertEqual(self.states(told), ["loading", "listening", "hearing", "listening", "hearing", "listening"])

    def test_its_own_speech(self):
        """The microphone hears the loudspeakers at a tenth of their sound. The name in a sentence of its own is no call, and that of the person is one."""
        [call] = self.made("Jarvis, manda o site rodar os testes.")
        talk = Talk(self.voice(silence(12) + call + silence(1), "--echo", "0.1", "--voice", "Microsoft Daniel"))
        talk.until({"state": "listening"})
        talk.say({"say": {"id": 1, "text": "O Jarvis está pronto."}}, {"say": {"id": 2, "text": "O site terminou os testes e agora espera por você. " * 12}})
        talk.until({"spoke": 1})
        self.assertEqual(self.states(talk.told), ["loading", "listening"])
        self.assertEqual(words_of(talk.until("heard")["heard"]["text"]), "manda o site rodar os testes".split())
        self.assertIn({"spoke": 2}, talk.told)


if __name__ == "__main__":
    unittest.main()
