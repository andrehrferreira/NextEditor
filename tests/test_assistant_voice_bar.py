"""What the bar and its icon say of the voice, and how the person mutes it. The pictures are in zig-out/voice/."""
import json
import os
import signal
import time
import unittest

from editor import wait_until
from test_assistant import PICTURES, PROJECTS, WM_HOTKEY, BarBase, user, window_of
from test_assistant_voice import VoiceBase
from test_lsp import is_running

MUTE_KEYS = 3
FILES = {"size": 497, "done": 0, "percent": 0, "from": "github.com", "problem": "", "hasProgram": True,
         "pieces": [{"name": "sherpa-onnx 2.0.4 with ONNX Runtime (MIT)", "licence": "Apache-2.0"}, {"name": "Silero VAD", "licence": "MIT"}, {"name": "Parakeet TDT 0.6B v3 of NVIDIA, int8", "licence": "CC-BY-4.0"}]}
PART = {**FILES, "done": 183, "percent": 36}
QUESTION = {"id": "q", "project": "Engine", "title": "Delete the old build folder?", "detail": "rm -rf build/old", "choices": ["Yes", "No"]}
STATES = {
    "listening": {"microphone": "listening"},
    "hearing": {"microphone": "hearing"},
    "muted": {"microphone": "muted"},
    "starting": {"microphone": "starting"},
    "no-microphone": {"microphone": "no-microphone", "problem": "The microphone is used by another program"},
    "stopped": {"microphone": "stopped"},
    "missing": {"microphone": "missing", "voiceFiles": FILES},
    "missing-question": {"microphone": "missing", "voiceFiles": FILES, "question": QUESTION},
    "missing-no-program": {"microphone": "missing", "voiceFiles": {**FILES, "hasProgram": False}},
    "missing-problem": {"microphone": "missing", "voiceFiles": {**PART, "problem": "Parakeet TDT 0.6B v3 of NVIDIA, int8 is not the file that was expected, so it was deleted"}},
    "downloading": {"microphone": "downloading", "voiceFiles": PART},
    "unpacking": {"microphone": "unpacking", "voiceFiles": {**FILES, "done": 497, "percent": 100}},
}


class VoiceBarTest(BarBase):
    PICTURES = PICTURES.parent / "voice"

    def last(self, what):
        return (self.did(what) or [{}])[-1]

    def press_dot(self, look):
        self.press(sum(look["microphone"]) / 2, 26)

    def test_every_state_can_be_read(self):
        for zoom in (1.25, 3):
            self.store.mkdir(exist_ok=True)
            (self.store / "settings.json").write_text(json.dumps({"assistant.zoom": zoom}), encoding="utf-8")
            self.bar(f"first-{zoom}", projects=PROJECTS)
            for state, shown in STATES.items():
                with self.subTest(state, zoom=zoom):
                    name = state if zoom < 3 else f"{state}-large"
                    self.show(name, projects=PROJECTS[:1], canWrite=True, **shown)
                    look = self.picture(name)
                    self.assertGreaterEqual(look["text"], 15.8 * zoom)
                    self.assertGreaterEqual(look["contrast"], 7)
            self.process.kill()
            self.process.wait()
            (self.folder / "bar.json.did").unlink()

    def test_a_press_and_the_keys_mute_and_hear_again(self):
        self.press_dot(self.bar("press", microphone="listening"))
        wait_until(lambda: self.did("set_muted"), 10, "a press on the dot did nothing")
        self.show("press-muted", microphone="muted")
        self.press_dot(self.picture("press-muted"))
        wait_until(lambda: len(self.did("set_muted")) == 2, 10, "a press on the dot does not hear again")
        self.show("press-hearing", microphone="hearing")
        self.picture("press-hearing")
        user.PostMessageW(self.window, WM_HOTKEY, MUTE_KEYS, 0)
        wait_until(lambda: len(self.did("set_muted")) == 3, 10, "the keys did nothing")
        self.assertEqual([each["isMuted"] for each in self.did("set_muted")], [True, False, True])
        self.assertEqual(self.did("show") + self.did("hide"), [])
        self.show("press-stopped", microphone="stopped")
        self.press_dot(self.picture("press-stopped"))
        wait_until(lambda: self.did("show"), 10, "a press does not start the voice again")
        self.show("press-missing", microphone="missing", voiceFiles=FILES)
        self.assertEqual(self.picture("press-missing")["microphone"], [0, 0])
        user.PostMessageW(self.window, WM_HOTKEY, MUTE_KEYS, 0)
        time.sleep(1)
        self.assertEqual(len(self.did("set_muted")), 3)

    def test_the_icon_says_it_and_the_keys_are_taken_only_while_there_is_a_voice(self):
        self.bar("icon")
        self.assertEqual(self.did("mute_keys"), [])
        self.assertEqual(self.last("icon")["text"], "NextEditor, assistant (Ctrl+Alt+J)")
        self.show("icon-hidden", isShown=False, microphone="listening", waiting=2)
        wait_until(lambda: self.last("icon")["waiting"] == 2, 10, "the icon has no number")
        self.assertEqual(self.last("icon")["text"], "NextEditor, assistant (Ctrl+Alt+J): 2 new\nListening (Ctrl+Alt+Shift+J)")
        green = self.last("icon")["tint"]
        self.show("icon-muted", isShown=False, microphone="muted")
        wait_until(lambda: "Muted" in self.last("icon")["text"], 10, "the icon does not say that it is muted")
        self.assertNotIn(self.last("icon")["tint"], (0, green))
        self.show("icon-off", isShown=False)
        wait_until(lambda: self.last("mute_keys")["keys"] == "", 10, "the keys stay taken without a voice")
        wait_until(lambda: self.last("icon")["tint"] == 0, 10, "the icon keeps its dot")

    def test_keys_of_another_program_are_said(self):
        self.bar("mute-taken", taken=["Ctrl+Alt+Shift+J"], microphone="listening")
        self.assertIn("Another program has Ctrl+Alt+Shift+J", self.last("mute_keys")["problem"])
        self.assertEqual(self.last("icon")["text"], "NextEditor, assistant (Ctrl+Alt+J)\nListening")

    def press_all(self, look):
        for y in range(60, int(look["height"]), 12):
            self.press(50, y)

    def test_one_button_brings_the_files_and_one_stops(self):
        self.press_all(self.bar("get", microphone="missing", voiceFiles=FILES))
        wait_until(lambda: self.did("get_voice_files"), 10, "no button brings them")
        self.show("stop", microphone="downloading", voiceFiles=PART)
        self.press_all(self.picture("stop"))
        wait_until(lambda: self.did("stop_voice_files"), 10, "no button stops them")
        before = len(self.did("get_voice_files"))
        self.show("no-program", microphone="missing", voiceFiles={**FILES, "hasProgram": False})
        self.press_all(self.picture("no-program"))
        self.assertEqual(len(self.did("get_voice_files")), before)


class MuteTest(VoiceBase):
    def test_muted_by_the_keys_ends_the_program_and_stays_after_a_restart(self):
        program = self.told("started")[0]["process"]
        time.sleep(2)  # until the bar knows that it listens
        user.PostMessageW(window_of(self.bar_process), WM_HOTKEY, MUTE_KEYS, 0)
        self.is_now("muted")
        wait_until(lambda: not is_running(program), 10, "the program still has the microphone")
        before = self.host_process()
        os.kill(before, signal.SIGTERM)
        wait_until(lambda: self.host_process() not in (0, before), 30, "nobody started the host again")
        self.agent = self.line()
        self.bar = self.agent.playing("bar", process=self.bar_process)
        self.assertEqual(self.state()["microphone"], "muted")


if __name__ == "__main__":
    unittest.main()
