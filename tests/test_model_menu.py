"""Checks the menu of the model below the message box when there is a key of OpenRouter: the models of Claude and those of OpenRouter are
in one list, and a model of Claude goes back to the account of before. A server on this computer stands for OpenRouter, and the key is
invented.

Build first (zig build), then: python scripts/test.py model_menu
"""
import json
import os
from unittest import mock

from editor import on_windows, wait_until
from test_agent import ENDS, AgentTest, say
from test_other_models import FakeOpenRouter, FakeRouter, done, text, write_key
from test_plan_login import use_plans
from test_services import new_key

MENU = 'click "The model, and how much it thinks"', "wait 20"
OTHER, EFFORT = "MiniMax M3", "As the model does by itself"
HAS_KEY = 'until "agentOtherKey":true', "wait 5"


class ModelMenuTest(AgentTest):
    def setUp(self):
        super().setUp()
        self.service, self.key = FakeOpenRouter(self), new_key()

    def options(self, *extra):
        return [*super().options(), "--host", f"--openrouter {self.service.address}", *extra]

    def panel(self, *steps, extra=()):
        """What each "state" said, and apart from it the names of each "names"."""
        said = super().panel(*steps, extra=extra)
        self.names = [[name for _, name, *_ in each["names"]] for each in said if "names" in each]
        return [each for each in said if "names" not in each]

    @on_windows  # Linux has no other models yet
    def test_one_list_has_the_models_of_both_and_goes_back(self):
        write_key(self.store, self.key)
        other, claude = self.panel(*MENU, *HAS_KEY, "names", f'click "{OTHER}"', "wait 5", *say("model Hi"), ENDS, "state",
                                   *MENU, "names", 'click "Opus"', "wait 5", *say("options"), ENDS)
        before, during = self.names
        self.assertLess(before.index("Opus"), before.index(OTHER))
        self.assertLess(before.index(OTHER), before.index(EFFORT))
        self.assertEqual((other["agentLast"], other["agentOther"]), ("Hello there", "OpenRouter \u00b7 MiniMax M3 \u00b7 $0.0123"))
        self.assertIn("Opus", during)
        self.assertIn("MiniMax M4", during)
        self.assertNotIn(EFFORT, during)
        self.assertEqual((claude["agentOther"], claude["agentModel"]), ("", "opus"))
        self.assertRegex(claude["agentLast"], "^model opus, .* account .claude$")
        self.assertEqual(len(self.service.asked), 1)

    def test_without_a_key_nothing_is_added(self):
        self.panel(*MENU, "wait 200", "names")
        self.assertIn("Opus", self.names[0])
        self.assertIn(EFFORT, self.names[0])
        self.assertEqual([name for name in self.names[0] if "MiniMax" in name or "OpenRouter" in name], [])

    def with_router(self):
        self.router, self.router_key = FakeRouter(self), new_key()
        return ("--host", f"--openrouter {self.service.address} --router {self.router.address}")

    def assert_no_entry(self, *names):
        self.assertIn("Opus", self.names[0])
        self.assertEqual([name for name in names if any(name in each for each in self.names[0])], [])

    @on_windows  # Linux has no other models yet
    def test_the_router_has_a_group_of_its_own_and_the_way_back_is_the_same(self):
        extra = self.with_router()
        write_key(self.store, self.key, router=self.router_key)
        grok, claude = self.panel(*MENU, *HAS_KEY, 'until "agentRouter":"there"', "wait 5", "names", 'click "Grok 4.7"', "wait 5", *say("model Hi"), ENDS, "state",
                                  *MENU, 'click "Opus"', "wait 5", *say("options"), ENDS, extra=extra)
        names = self.names[0]
        self.assertLess(names.index("Opus"), names.index(OTHER))
        self.assertLess(names.index(OTHER), names.index("Grok 4.7"))
        self.assertEqual([names.count(name) for name in ("Grok 4.7", "Grok Code Fast 1", "Kimi K3.1 Pro", "Kimi For Coding", "Grok 4.6")], [1, 1, 2, 1, 0], "Kimi K3.1 Pro is at OpenRouter too")
        self.assertEqual((grok["agentLast"], grok["agentOther"]), ("Hello there", "Your router \u00b7 Grok 4.7"))
        self.assertEqual((claude["agentOther"], claude["agentModel"]), ("", "opus"))
        self.assertRegex(claude["agentLast"], "^model opus, .* account .claude$")
        self.assertEqual(([asked["headers"]["authorization"] for asked in self.router.asked], self.service.asked), ([f"Bearer {self.router_key}"], []))

    @on_windows  # Linux has no other models yet
    def test_another_model_of_the_router_can_be_typed_and_none_of_claude(self):
        extra = self.with_router()
        write_key(self.store, self.key, router=self.router_key)
        field = 'click "##router-model"', "wait 5"
        said = self.panel(*MENU, 'until "agentRouter":"there"', "wait 5", *field, "type cc/claude-opus-5-6", "wait 5", "key enter", "wait 5", "state", *field, "key ctrl+a", "type xai/grok-4.6", "wait 5", "key enter", "wait 5", extra=extra)
        self.assertEqual([each["agentOther"] for each in said], ["", "Your router \u00b7 Grok 4.6"])

    @on_windows  # Linux has no other models yet
    def test_without_a_key_of_the_router_one_line_says_so(self):
        self.panel(*MENU, 'until "agentRouter":"no key"', "wait 5", "names", extra=self.with_router())
        self.assertIn("Type its key in the page AI Services", self.names[0])
        self.assert_no_entry("Grok 4.7", "Kimi For Coding", "##router-model")

    @on_windows  # Linux has no other models yet
    def test_without_a_router_nothing_is_added(self):
        extra = self.with_router()
        write_key(self.store, self.key, router=self.router_key)
        self.router.stop()
        self.panel(*MENU, 'until "agentRouter":"gone"', "wait 5", "names", extra=extra)
        self.assert_no_entry("Grok 4.7", "Type its key in the page AI Services", "##router-model")

    @on_windows  # Linux has no other models yet
    def test_a_check_without_a_stand_in_never_asks_the_router_of_the_person(self):
        write_key(self.store, self.key, router=new_key())
        said = self.panel(*MENU, *HAS_KEY, 'until "agentRouter":"off"', "wait 400", "names", "key escape", "run tools.services", "wait 200")[-1]
        self.assertEqual(said["agentRouter"], "off")
        self.assert_no_entry("Grok 4.7", "Type its key in the page AI Services", "##router-model")

    @on_windows  # Linux has no other models yet
    def test_it_goes_back_to_the_account_of_before_also_after_a_restart(self):
        self.two_accounts()
        write_key(self.store, self.key)
        self.settle({**self.stored(), "account": self.path(".claude-accounts/studio")})
        self.assertEqual(self.panel(*MENU, *HAS_KEY, f'click "{OTHER}"', "wait 5", *say("model Hi"), ENDS)[-1]["agentAccount"], "OpenRouter")
        self.settle({**self.stored(), "account": self.path(".claude")})  # chosen in another project meanwhile
        said = self.panel(*MENU, *HAS_KEY, 'click "Haiku"', "wait 5", *say("options"), ENDS)[-1]
        self.assertEqual((said["agentAccount"], said["agentOther"]), ("Studio", ""))
        self.assertRegex(said["agentLast"], "^model haiku, .* account studio$")

    @on_windows  # Linux has no other models yet
    def test_an_answer_of_openrouter_ends_before_claude_goes_on(self):
        write_key(self.store, self.key)
        chosen = self.place / "chosen.png"  # the picture tells the service that Claude was chosen
        self.service.answer = 200, [text("Hello "), lambda: wait_until(chosen.is_file), text("there"), done()]
        said = self.panel(*MENU, *HAS_KEY, f'click "{OTHER}"', "wait 5", *say("model Hi"), 'until "agentAnswering":true', *MENU, 'click "Opus"', "wait 10", f"shot {chosen.as_posix()}", ENDS, *say("options"), ENDS)[-1]
        self.assertEqual(self.asked("set_model", ".claude-openrouter"), [], "no model of Claude is asked of the process of the other one")
        self.assertIn("text: Hello there", said["agentLines"])
        self.assertRegex(said["agentLast"], "^model opus, .* account .claude$")

    @on_windows  # Linux has no other models yet
    def test_all_of_it_can_be_reached_in_a_small_window(self):
        write_key(self.store, self.key)
        said = self.panel(*MENU, *HAS_KEY, f'move "{OTHER}"', "wheel -20", "wait 5", 'click "High"', "wait 5", *MENU, 'click "Opus"', "wait 5", extra=("--size", "1000x600", "--set", "appearance.scale=150"))[-1]
        self.assertEqual((said["agentModel"], said["agentEffort"]), ("opus", "high"))

    def test_a_plan_of_kimi_answers_one_conversation_and_claude_comes_back(self):
        plans = use_plans(self, "kimi", "grok", logged_in=["kimi"])
        trust = 'click "Yes, I trust it"', "wait 5"
        first, kimi, chosen, claude = self.panel(*MENU, 'until "agentPlansIn":["kimi/"]', "see Log in to Grok...", "names", 'click "Usual model"', "wait 5", "state", *trust, *say("hello"), ENDS, "state",
                                                 *MENU, "names", 'click "ACP Pro"', "wait 5", "state", *MENU, 'click "Opus"', "wait 5", extra=plans)
        before, during = self.names
        self.assertIn("Log in to Grok...", before)
        self.assertEqual((first["agentProvider"], first["agentModel"]), ("kimi", ""))
        self.assertTrue(any("hello" in line for line in kimi["agentLines"]))
        self.assertNotIn("Usual model", during)
        self.assertLess(during.index("Opus"), during.index("ACP Pro"))
        self.assertEqual((chosen["agentProvider"], chosen["agentModel"]), ("kimi", "acp/pro"))
        self.assertEqual((claude["agentProvider"], claude["agentModel"]), ("claude", "opus"))
        self.assertNotIn("agent.provider", (self.store / "settings.json").read_text(encoding="utf-8") if (self.store / "settings.json").is_file() else "")

    def test_kimi_offers_auto_and_not_the_mode_that_never_asks(self):
        plans = use_plans(self, "kimi", logged_in=["kimi"])
        modes = {"now": "default", "all": ["default", "plan", "auto", "yolo"], "about": {"yolo": "Routine work runs by itself. Sensitive actions can still ask", "auto": "Run unattended"}}
        menu = 'click "What it can do by itself"', "wait 20"
        with mock.patch.dict(os.environ, FAKE_ACP_MODES=json.dumps(modes)):
            said = self.panel(*MENU, 'until "agentPlansIn":["kimi/"]', "wait 5", 'click "Usual model"', "wait 5", 'click "Yes, I trust it"', "wait 5", *say("hello"), ENDS,
                              *menu, "names", 'click "Auto"', "wait 5", *say("show_mode"), ENDS, "state", 'click "Account in use"', "wait 20", "names", extra=plans)[0]
        self.assertIn("Add account", self.names[1], "the bar below leads to the accounts, and not to those of Claude")
        self.assertIn("Auto", self.names[0])
        self.assertNotIn("Never ask", self.names[0])
        self.assertEqual(said["agentMode"], "auto")
        self.assertTrue(any("MODE yolo" in line for line in said["agentLines"]), said["agentLines"])

    def test_without_its_program_a_plan_leads_to_the_accounts(self):
        said = self.panel(*MENU, 'click "Log in to Kimi..."', "wait 10", extra=use_plans(self))[-1]
        self.assertEqual((said["agentPage"], said["agentProvider"]), ("accounts", "claude"))
