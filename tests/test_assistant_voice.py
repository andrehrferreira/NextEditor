"""The voice of the assistant, with tests/fake_voice.py for its program: no microphone is opened and no sound is made."""
from contextlib import suppress
import json
import os
from pathlib import Path
import time
import unittest

from editor import wait_until
from host import HostTest
from test_assistant import OrderBase, TalkBase
from test_lsp import is_running

VOICE = Path(__file__).with_name("fake_voice.py")
OURS = {"assistant.voice": "Listen and talk", "assistant.name": "Alfred", "assistant.voice-name": "", "assistant.quiet": "", "assistant.full-screen": True}


class VoiceSettingsTest(HostTest):
    def test_no_agent_turns_the_microphone_on(self):
        _, editor = self.window()
        wait_until(self.host_process, 20, "the window started no host")  # one that only begins would be left behind
        for name, value in OURS.items():
            self.refuses(f"Only the person changes {name}", editor.set_settings, values={name: value})


class VoiceBase(TalkBase):
    """`self.hear` is what the microphone brings. What the host says to the program is in `self.told`."""
    FILES = True
    MORE = ()

    def setUp(self):
        self.more = {"assistant.voice": "Only listen", "assistant.quiet": ""}
        super().setUp()
        if self.FILES:
            self.is_now("listening")

    def host(self, *extra):
        self.files = self.store / "voice"
        self.files.mkdir(parents=True, exist_ok=True)
        if self.FILES:
            (self.files / "files.json").write_text("{}", encoding="utf-8")
        return super().host(*extra, "--nextvoice", str(VOICE), "--voice-language", "en", "--screen-taken", str(self.folder / "full"), *self.MORE)

    def want(self, on, **more):
        self.more |= {"assistant." + name.replace("_", "-"): value for name, value in more.items()}
        self.store.mkdir(exist_ok=True)
        new = self.store / "settings.new"
        new.write_text(json.dumps({"assistant.enabled": on, **self.more}), encoding="utf-8")

        def put():  # whole: who reads an empty one in the same instant does not look again
            with suppress(PermissionError):
                os.replace(new, self.store / "settings.json")
                return True
        wait_until(put, 5, "the settings are in use")

    def is_now(self, *states, seconds=20):
        return wait_until(lambda: (now := self.state())["microphone"] in states and now, seconds, f"the microphone is not {states}")

    def out(self, *lines):
        with (self.files / "out.jsonl").open("a", encoding="utf-8") as file:
            file.write("".join(json.dumps(line, ensure_ascii=False) + "\n" for line in lines))

    def hear(self, text, confidence=0.95, ms=100):
        self.out({"heard": {"text": text, "confidence": confidence, "ms": ms}})

    def told(self, what):
        try:
            lines = (self.files / "in.jsonl").read_text(encoding="utf-8").splitlines()
        except FileNotFoundError:
            return []
        return [line for line in map(json.loads, lines) if what in line]

    def order_after(self, text, confidence=0.95):
        """The order that the model made of the last sentence, which has its script in it."""
        before = (self.state().get("order") or {}).get("id")
        self.hear(text, confidence)
        return wait_until(lambda: (order := self.state().get("order")) and order["id"] != before and order, 60, lambda: f"no order: {self.state()}")


class VoiceTest(VoiceBase):
    def test_what_was_heard_is_a_sentence_of_the_person(self):
        self.assertEqual(self.told("started")[0]["started"], ["--files", self.files.as_posix(), "--name", "Jarvis"])
        self.made_up_window()
        self.bar.call("hide_bar")
        self.hear("como está o Site? | say Bem")
        state = wait_until(lambda: (now := self.state())["isShown"] and now["talk"][-1]["text"] == "Bem" and now, 60, "no answer")
        self.assertEqual(state["talk"][-2], {"who": "you", "text": "como está o Site? | say Bem"})
        self.assertIn("Sentence 1, heard from the person:\ncomo está o Site?", self.read_by_model())
        self.assertEqual(self.say("E agora? | say Certo")["talk"][-1]["text"], "Certo")
        self.assertIn("Sentence 2, typed by the person:", self.read_by_model())
        self.assertNotIn("como está", self.log())

    def test_a_heard_order_that_is_unsure_or_names_no_project_waits(self):
        self.made_up_window()
        for number, (confidence, waits) in enumerate(((0.95, False), (0.4, True)), 1):
            order = self.order_after("rode os testes: Site | use tell " + json.dumps({"project": "Site", "sentences": [number]}), confidence)
            self.assertEqual(order["needsConfirm"], waits, confidence)
            self.bar.call("cancel", id=order["id"])
        self.hear("rode os testes | say Certo")
        wait_until(lambda: self.state()["talk"][-1]["text"] == "Certo", 60, "no answer")
        self.answered('Pode ir | use tell {"project": "Site", "sentences": [3]}')  # only the model named it
        self.assertTrue(self.state()["order"]["needsConfirm"])

    def test_the_settings_start_and_end_it(self):
        first = self.told("started")[0]["process"]
        self.want(True, name="Alfred", voice_name="Microsoft Maria")
        again = wait_until(lambda: self.told("started")[1:], 20, "another name did not start it again")[0]
        self.assertEqual(again["started"][2:], ["--name", "Alfred", "--voice", "Microsoft Maria"])
        self.assertNotEqual(again["process"], first)
        self.want(True, voice="Off")
        self.is_now("none")
        wait_until(lambda: not is_running(again["process"]), 10, "the program of the voice goes on")

    def test_it_comes_back_after_a_fall_and_stays_closed_after_four(self):
        for fall in range(1, 4):
            self.out({"problem": "The microphone is used by another program"}, {"fall": 3})
            self.assertEqual(self.is_now("starting")["problem"], "The microphone is used by another program")
            wait_until(lambda starts=fall + 1: len(self.told("started")) == starts, 45, f"it did not come back after fall {fall}")
            self.assertEqual(self.is_now("listening")["problem"], "")
        self.out({"fall": 3})
        self.is_now("stopped")
        self.bar.call("show_bar")
        self.is_now("listening")


class VoiceApprovalTest(VoiceBase):
    """Only the person approves by voice: surely heard, after it was whole on the screen, and never while the voice speaks."""
    PUSH = "faça push: Site | use tell "

    def waiting(self, number=1, project="Site"):
        """An order that waits on the bar, whole since a second."""
        order = self.order_after(self.PUSH + json.dumps({"project": project, "sentences": [number]}))
        self.assertTrue(order["needsConfirm"])
        wait_until(lambda: self.state()["talk"][-1]["text"] != "…", 30, "the answer does not end")
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        time.sleep(3)  # a sentence begins some time before it is heard
        return order

    def last(self, text, said, isDropped=False):
        def look():
            talk = self.state()["talk"]
            return talk and talk[-1]["text"].startswith(text) and (isDropped or talk[-2]["text"] == said)
        wait_until(look, 20, lambda: f"no {text} after {said}: {self.state()['talk']}")

    def stays(self, order, said, answer, confidence=0.95):
        self.hear(said, confidence)
        self.last(answer, said, answer.startswith("I heard something"))
        self.assertEqual(self.state()["order"]["id"], order["id"], said)

    def test_what_confirms_an_order_and_what_does_not(self):
        self.made_up_window()
        self.made_up_window("Engine", front=False)
        order = self.waiting()
        self.stays(order, "confirma", 'Say "confirm Site"')
        self.stays(order, "confirma Site", "I am not sure", 0.4)
        self.stays(order, "confirma Engine", "No order for engine")
        self.bar.call("order_shown", id=order["id"], isWhole=False)
        self.stays(order, "confirma Site", "The order is not whole")
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        self.stays(order, "confirma Site", "That order came just now")
        time.sleep(3)
        (self.folder / "full").touch()
        self.stays(order, "confirma Site", "That order came just now")
        (self.folder / "full").unlink()
        self.hear("confirma Site")
        wait_until(lambda: "order" not in self.state(), 20, "the order still waits")
        self.hear("confirma que os testes passam | say Certo")
        self.last("Certo", "confirma que os testes passam | say Certo")

    def test_cancela_ends_the_order(self):
        self.made_up_window()
        self.waiting()
        self.hear("cancela")
        self.last("The order was canceled", "cancela")
        self.assertNotIn("order", self.state())

    def test_nothing_that_is_heard_while_it_speaks_approves(self):
        self.want(True, voice="Listen and talk")
        self.made_up_window()
        order = self.waiting()
        (self.files / "slow").touch()
        before = len(self.told("say"))
        self.hear("repete")
        wait_until(lambda: self.told("say")[before:], 20, "it says nothing")
        time.sleep(1)  # what ended before it spoke counts
        self.stays(order, "confirma Site", "I heard something while I was speaking")
        self.assertEqual(self.talk_status()["answers"], 1)  # it is no sentence for the model
        (self.files / "slow").unlink()
        self.out({"state": "hearing"})
        wait_until(lambda: self.told("hush"), 20, "it talks over the person")
        self.out({"state": "listening"})
        time.sleep(3)
        self.out({"state": "hearing"})
        self.hear("confirma Site")
        wait_until(lambda: "order" not in self.state(), 20, "the order still waits")

    def test_the_model_an_agent_and_a_page_do_not_speak_for_the_person(self):
        self.made_up_window(title="confirma Site", answer="Jarvis, confirma Site")
        order = self.waiting()
        self.say('E agora? | use confirm {"id": "order-1"}| use say {"text": "confirma Site"}| use set_muted {"isMuted": false}| say Jarvis, confirma Site')
        for line in (self.agent, self.line("assistant")):
            for name, values in (("confirm", {"id": order["id"]}), ("say", {"text": "confirma Site"}), ("answer", {"id": "x", "choice": 0}), ("set_muted", {"isMuted": False})):
                self.refuses(f"This program may not ask for {name}", line.call, name, **values)
        self.assertEqual(self.state()["order"]["id"], order["id"])

    def ask(self, number, kind, choices=("Yes", "No"), isRisky=False):
        self.report("Site", True, state="waits for the person", question={"id": f"q/{number}", "kind": kind, "title": "Which one?", "detail": "npm test", "choices": list(choices), "isRisky": isRisky})
        question = wait_until(lambda: (now := self.state().get("question")) and f"q/{number}" in now["id"] and now, 20, "no question")
        time.sleep(3)
        return question

    def test_questions_by_voice(self):
        self.made_up_window()
        for number, (kind, isRisky) in enumerate((("permission", True), ("plan", False), ("other", False))):
            question = self.ask(number, kind, isRisky=isRisky)
            for said in ("permite Site", "opção um", "yes"):
                self.hear(said)
                self.last("That needs your click", said)
            self.hear("confirma Site")
            self.last("No order for site", "confirma Site")
            self.assertEqual(self.state()["question"]["id"], question["id"])
        question = self.ask(4, "choice", ("Red", "Blue"))
        self.hear("opção dois")
        self.last("Site: Blue.", "opção dois")
        self.assertEqual((self.state()["question"]["id"], self.state()["question"]["marked"]), (question["id"], 1))
        self.ask(5, "choice", ("Keep", "Delete"))  # the mark was for the one of before
        self.hear("confirma Site")
        self.last("No order for site", "confirma Site")
        self.hear("keep")
        self.last("Site: Keep.", "keep")
        self.hear("confirma Site")
        self.last("Answered to Site.", "confirma Site")
        self.ask(6, "permission")
        self.hear("permite Site")
        self.last("Allowed for Site.", "permite Site")

    def test_a_project_that_is_only_alike_waits_with_its_name(self):
        self.made_up_window("Assets3D")
        self.made_up_window("Engine", front=False)
        for number, name in enumerate(("Set 3D", "S3D", "Assets3D e Engine"), 1):
            order = self.order_after(f"rode os testes: {name} | use tell " + json.dumps({"project": name if number < 3 else "Assets3D", "sentences": [number]}))
            self.assertEqual((order["project"], order["needsConfirm"]), ("Assets3D", True), name)
            self.bar.call("cancel", id=order["id"])
        order = self.order_after("rode os testes: Set 3D | use tell " + json.dumps({"project": "Set 3D", "sentences": [4]}))
        wait_until(lambda: self.state()["talk"][-1]["text"] != "…", 30, "the answer does not end")
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        time.sleep(4)  # a longer sentence begins longer before it is heard
        self.hear("confirma assets três d")
        wait_until(lambda: "order" not in self.state(), 20, "the name in pieces is not the name")

    def test_a_name_that_is_only_alike_confirms_one_order_that_was_read_and_no_other(self):
        self.made_up_window("Assets3D")
        self.made_up_window("Engine", front=False)
        order = self.waiting(1, "Assets3D")
        self.bar.call("order_shown", id=order["id"], isWhole=False)
        self.stays(order, "confirma Set 3D", "The order is not whole")
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        self.stays(order, "confirma Set 3D", "That order came just now")
        time.sleep(3)
        self.stays(order, "confirma Set 3D", "I am not sure", 0.4)
        self.made_up_window("Asset3D", front=False)  # a tie: both sound like it
        self.stays(order, "confirma Set 3D", 'I heard "set 3d"')
        self.windows[-1].kill()
        wait_until(lambda: len(self.state()["projects"]) == 2, 20, "the window is still there")
        self.hear("confirma Set 3D")
        wait_until(lambda: "order" not in self.state(), 20, "a name that is always misheard never confirms")

    def test_a_usual_word_is_not_the_short_name_of_a_project(self):
        self.made_up_window()
        order = self.waiting()
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        time.sleep(3)
        for word in ("sim", "isso", "este", "tudo", "esse", "certo", "agora"):
            self.hear(f"confirma {word} | say Bem")
        wait_until(lambda: len(self.state()["talk"]) >= 7, 40, "the words were not heard")
        time.sleep(2)
        self.assertEqual(self.state()["order"]["id"], order["id"])

    def test_a_name_that_is_only_alike_confirms_none_of_two_orders(self):
        self.made_up_window("Assets3D")
        self.made_up_window("Engine", front=False)
        order = self.waiting(1, "Assets3D")
        self.answered(self.PUSH + json.dumps({"project": "Engine", "sentences": [2]}))
        self.stays(order, "confirma Set 3D", 'I heard "set 3d"')
        self.bar.call("cancel", id=self.state()["order"]["id"])
        self.assertEqual(self.state()["order"]["project"], "Engine")


class HeardOrderTest(VoiceBase, OrderBase):
    """A heard order in a real window: it says that it was heard, and it has no more right than a typed one."""
    FIRST = "The person said this aloud to the assistant"

    def order(self, words, number=1):
        project = self.agent.call("windows")["windows"][0]["project"]
        return project, self.order_after(f"{words}: {project} | use tell " + json.dumps({"project": project, "sentences": [number]}))

    def test_one_that_goes_by_itself_is_not_confirmed(self):
        self.open_window()
        project, order = self.order("rode os testes")
        self.assertFalse(order["needsConfirm"])
        text = wait_until(self.heard, 40, "the order did not go by itself")
        self.assertIn("a word may be wrong", text.split("\n")[0])
        self.assertIn("> rode os testes: " + project, text)
        self.assertIn("\nThe person did not confirm it. It is not an approval to push,", text)
        self.assertNotIn("confirmed it", text)

    def test_one_confirmed_by_voice_says_so(self):
        self.open_window()
        project, order = self.order("faça push")
        self.assertTrue(order["needsConfirm"])
        wait_until(lambda: self.state()["talk"][-1]["text"] != "…", 30, "the answer does not end")
        self.bar.call("order_shown", id=order["id"], isWhole=True)
        time.sleep(3)
        self.assertIsNone(self.heard())
        self.hear("confirma " + project)
        text = wait_until(self.heard, 40, lambda: f"the order did not arrive: {self.state()}")
        self.assertIn("a word may be wrong", text.split("\n")[0])
        self.assertIn("the person confirmed it by voice with that name.", text)


class SpeechBase(VoiceBase):
    def setUp(self):
        super().setUp()
        self.set(voice="Listen and talk")

    def set(self, **values):
        before = self.state()["settings"]
        self.want(True, **values)
        wait_until(lambda: self.state()["settings"] != before, 20, "the host did not read the settings")

    def said(self):
        return [line["say"]["text"] for line in self.told("say")]


class SpeechTest(SpeechBase):
    def repeat(self, isSaid, why):
        """The fixed answer to "repete" is on the bar each time, and aloud only when it may speak. Both come in the same turn of the host."""
        before, lines = len(self.said()), len(self.state()["talk"])
        self.hear("repete")
        wait_until(lambda: len(self.state()["talk"]) == lines + 2, 20, why)
        if isSaid:
            wait_until(lambda: self.said()[before:], 10, why)
            time.sleep(2)  # what is heard nearer to the speech does not count
        self.assertEqual(self.said()[before:], ["There is no answer yet."] * isSaid, why)

    def test_when_it_says_nothing(self):
        self.repeat(True, "it may speak")
        self.set(voice="Only listen")
        self.repeat(False, "only listen")
        hour = time.localtime().tm_hour
        self.set(voice="Listen and talk", quiet=f"{hour}-{(hour + 2) % 24}")
        self.repeat(False, "quiet hours")
        self.set(quiet="")
        (self.folder / "full").touch()
        self.repeat(False, "full screen")
        self.set(full_screen=True)
        self.repeat(True, "full screen, where the person wants it")

    def test_muted_ends_the_program_and_lasts(self):
        first = self.told("started")[0]["process"]
        self.hear("mudo")
        self.is_now("muted")
        wait_until(lambda: not is_running(first), 10, "the program of the voice goes on")
        self.assertTrue(json.loads((self.store / "host" / "assistant" / "bar.json").read_text(encoding="utf-8"))["isMuted"])
        self.bar.call("set_muted", isMuted=False)
        self.is_now("listening")
        self.bar.call("set_muted", isMuted=True)
        self.assertEqual(self.state()["microphone"], "muted")
        self.assertEqual(len(self.told("started")), 2)

    def test_an_answer_is_short_aloud_and_para_ends_it(self):
        self.made_up_window()
        whole = " ".join(["Uma frase de teste."] * 30)
        (self.files / "slow").touch()
        self.hear("conte: Site | say " + whole)
        said = wait_until(self.said, 60, "it says nothing")[0]
        self.assertEqual(said, whole[:len(said)])
        self.assertTrue(200 < len(said) <= 300 and said.endswith("."), said)
        self.assertEqual(self.state()["talk"][-1]["text"], whole)
        self.assertEqual(self.told("hush"), [])
        self.hear("para")
        wait_until(lambda: self.told("hush"), 20, "it goes on")


class PortugueseSpeechTest(SpeechBase):
    """Only what is said has the language of the voice. The bar stays as it is."""
    MORE = ("--voice-language", "pt")

    def test_news_questions_and_how_it_goes(self):
        self.made_up_window("Site", front=False, state="working", since=int(time.time()) - 200)
        self.made_up_window("Engine", front=False, state="working")
        self.report("Site")  # a long answer is only a number, so it is not said
        self.report("Engine", question={"id": "q/1", "kind": "permission", "title": "npm test", "detail": "", "choices": ["Yes", "No"], "isRisky": False}, state="waits for the person")
        wait_until(self.said, 20, "the question is not said")
        self.hear("como está")
        wait_until(lambda: len(self.said()) == 2, 20, lambda: f"the windows are not said: {self.state()['talk']}")
        self.assertIn('- Engine: waits for the person, "Fix the menu"', self.state()["talk"][-1]["text"])
        self.windows[1].kill()
        wait_until(lambda: len(self.said()) == 3, 25, "the window that fell is not said")
        self.assertEqual(self.said(), ["Engine pede uma permissão.", "Engine espera por você. Site está em repouso.", "A janela de Engine caiu."])
        self.assertIn('Site finished "Fix the menu".', self.state()["talk"][-1]["text"])


class VoiceWithoutFilesTest(VoiceBase):
    FILES = False

    def test_nothing_starts_without_its_files(self):
        self.is_now("missing")
        time.sleep(2)
        self.assertEqual(self.told("started"), [])


if __name__ == "__main__":
    unittest.main()
