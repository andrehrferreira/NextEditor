"""Checks the mods: Python inside of the editor, which changes it while it runs.

Build first (zig build), then: python scripts/test.py mods
"""
import json
import subprocess
import textwrap
import time
import unittest

from editor import FolderTest, command, connect, nexteditor, on_windows, wait_until
from test_agent import ENDS, OPEN, AgentTest, agent, say


@on_windows
class ModTest(FolderTest):
    """What the classes here share. It has no test of its own."""

    def mod(self, name, code):
        """Writes a mod of the user."""
        file = self.store / "mods" / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(textwrap.dedent(code), encoding="utf-8", newline="\n")
        return file

    def named(self, editor, name):
        return next((mod for mod in editor.mods() if mod["name"] == name), {})

    def wait_mod(self, editor, name, **wanted):
        """Waits until the mod has these values, where a text only has to be a part."""
        def is_there():
            mod = self.named(editor, name)
            return mod if all(value in mod.get(key, "") if isinstance(value, str) else mod.get(key) == value for key, value in wanted.items()) else None
        return wait_until(is_there, 20, f"{name} never had {wanted}: it is {self.named(editor, name)}")

    def wait_said(self, editor, text, since=0):
        return wait_until(lambda: [line for line in editor.log(since=since, limit=500)["messages"] if text in line], 20, f"the log never had {text}")

    def names(self, editor):
        """All that can be pressed, as "panel/name"."""
        return {f"{panel}/{item[0]}" for panel, items in editor.window()["panels"].items() for item in items}


class LoadTest(ModTest):
    def test_command_panel_and_events(self):
        self.write("a.txt", "one\n")
        self.mod("tools.py", """
            import editor
            from editor import ui

            def draw():
                ui.value("Clicks", editor.state.get("clicks", 0))
                if ui.button("Add"):
                    editor.state["clicks"] = editor.state.get("clicks", 0) + 1
                    print("clicks", editor.state["clicks"])
                with ui.child("list", height=60):
                    for name in ("same", "same"):
                        ui.button(name)

            editor.panel("Tools of mine", draw)
            editor.command("tools.shout", "Shout", lambda: print("shouted in", editor.folder.split("/")[-1]))
            for event in ("open", "close", "save", "document"):
                editor.on(event, lambda path, event=event: print(event, path))
        """)
        ed = self.start()
        mod = self.wait_mod(ed, "tools", state="running")
        self.assertEqual((mod["commands"], mod["panels"]), (["tools.shout"], ["Tools of mine"]))
        self.assertNotIn("error", mod)
        self.assertIn("Tools of mine/Add", self.names(ed))
        ed.window_input(steps=['click "Tools of mine/Add"', 'click "Tools of mine/Add"', 'click "Tools of mine/same:2"'])
        self.wait_said(ed, "clicks 2")
        self.assertIn("shouted in folder", str(ed.command("tools.shout")["messages"]))
        self.assertIn("tools.shout", [command["id"] for command in ed.commands()])
        ed.open(path="a.txt")
        self.wait_said(ed, "open a.txt"), self.wait_said(ed, "document a.txt")
        ed.replace("a.txt", "one", "two", save=True)
        self.wait_said(ed, "save a.txt")
        ed.close_document(path="a.txt")
        self.wait_said(ed, "close a.txt"), self.wait_said(ed, "document None")
        ed.command("tools/panel/Tools of mine")
        self.assertNotIn("Tools of mine/Add", self.names(ed))
        self.assertNotIn("error", self.named(ed, "tools"))

    def test_new_panel_leaves_the_keyboard_where_it_is(self):
        self.write("a.txt", "")
        ed = self.start()
        ed.open(path="a.txt")
        ed.window_input(steps=["type one", "wait 5"])
        self.mod("late.py", "import editor\nfrom editor import ui\neditor.panel('Late', lambda: ui.button('Here'))\n")
        wait_until(lambda: "Late/Here" in self.names(ed), 20, "the panel never came")
        ed.window_input(steps=["type two", "wait 5"])
        self.assertEqual(ed.read("a.txt").strip(), "onetwo")

    def test_folder_with_modules_reloads_all_of_them(self):
        self.mod("big/__init__.py", "from .words import WORD\nprint('the word is', WORD)\n")
        words = self.mod("big/words.py", "WORD = 'first'\n")
        ed = self.start()
        self.wait_said(ed, "the word is first")
        words.write_text("WORD = 'second'\n", encoding="utf-8")
        self.wait_said(ed, "the word is second")

    def test_without_mods_python_does_not_start(self):
        ed = self.start()
        self.assertEqual(ed.mods(), [])
        logs = "".join(file.read_text(encoding="utf-8") for file in (self.store / "reports/logs").glob("*.log"))
        self.assertNotIn("Python started", logs)

    def test_new_mod_works(self):
        ed = self.start()
        ed.command("mods.new")
        file = self.store / "mods/new_mod.py"
        self.assertTrue(file.is_file())
        self.assertEqual(ed.status()["document"], file.as_posix())
        mod = self.wait_mod(ed, "new_mod", state="running", panels=["My mod"])
        ed.window_input(steps=["until My mod/Click me", 'click "My mod/Click me"'])
        self.assertNotIn("error", self.named(ed, "new_mod"))
        ed.window_input(steps=['double "center/new_mod.py"'])
        ed.change_code(path=file.as_posix(), text=file.read_text(encoding="utf-8").replace("Click me", "Press me"), save=True)
        self.assertIn("My mod/Press me", self.names(ed))
        ed.command("mods.new")
        self.wait_mod(ed, "new_mod_2", state="running")
        self.assertEqual(mod["commands"], ["mod_new_mod.upper"])


class AgentsTest(ModTest, AgentTest):
    """What a mod knows of the agents: the same as the column Work, and nothing that the person or an agent wrote."""
    WATCH = """
        import json
        import editor

        seen = {"revision": 0}

        def look():
            if seen["revision"] == editor.agents_revision:
                return
            seen["revision"] = editor.agents_revision
            chats = editor.agents()
            print("agents:", json.dumps([seen["revision"], chats]))
            chats[0]["agents"].clear()  # only its own copy

        editor.on("frame", look)
    """

    def watched(self, script, *steps):
        """An editor in which Claude does the script and the person the steps, with a mod that writes what it knows to the log."""
        self.mod("watch.py", self.WATCH)
        self.write("t", script)
        process = subprocess.Popen(command(*OPEN, *say("do t"), ENDS, *steps, "wait 1000000", folder=self.folder, extra=self.options()), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self)

    def looks(self, ed):
        """All that the mod saw, as pairs of the number and the conversations."""
        return [json.loads(line.partition("agents: ")[2]) for line in ed.log(limit=500)["messages"] if "agents: " in line]

    def wait_states(self, ed, **wanted):
        """Waits until the agents have these states, and returns the conversation."""
        def look():
            looks = self.looks(ed)
            return looks and {each["name"]: each["state"] for each in looks[-1][1][0]["agents"]} == wanted and looks[-1][1][0]
        return wait_until(look, 30, f"the agents never were {wanted}")

    def test_mod_knows_what_the_work_shows(self):
        began = int(time.time())
        ed = self.watched("|".join([agent("castle", seconds=90), agent("farm", seconds=2), agent("mill", seconds=2, fails=True), agent("well", seconds=90, tool="SubagentHandback", input={"message": "Secret words."}), "say begun"]))
        self.wait_states(ed, castle="working", farm="done", mill="failed", well="working")
        used = [{"input": 21958, "output": 1300, "cache": 48954} if name in ("farm", "mill") else {"input": 20956, "output": 1230, "cache": 14000} for name in ("castle", "well", "farm", "mill")]
        def is_counted():
            agents = {each["name"]: each for each in self.looks(ed)[-1][1][0]["agents"]}
            return [{key: agents[name][key] for key in ("input", "output", "cache")} for name in ("castle", "well", "farm", "mill")] == used
        wait_until(is_counted, 30, "the tokens never came")
        chat = self.looks(ed)[-1][1][0]
        self.assertEqual({key: chat[key] for key in ("title", "state", "active")}, {"title": "About do t", "state": "2 running in the background", "active": True})
        self.assertTrue(chat["session"])
        castle, well, *ended = chat["agents"]
        self.assertEqual({key: castle[key] for key in ("name", "kind", "description", "doing")}, {"name": "castle", "kind": "Explore", "description": "Checks the castle", "doing": "Bash  Runs the tests"})
        self.assertEqual((well["name"], well["doing"]), ("well", "SubagentHandback"), "the text for a tool that the editor does not know can be an answer")
        self.assertEqual([each["doing"] for each in ended], ["", ""])
        for each in chat["agents"]:
            self.assertTrue(began <= each["since"] <= time.time(), each)
        told = {each["name"]: (each["in"], each["out"], each["cache"], each["working"]) for each in ed.status()["agentTokens"] if each["name"] != "main"}
        self.assertEqual({each["name"]: (each["input"], each["output"], each["cache"], each["state"] == "working") for each in chat["agents"]}, told)
        all_of_it = json.dumps(self.looks(ed))
        for secret in ("Secret", "Look at all", "I look first", "All is well", "begun", "example.com", "Claude Code"):
            self.assertNotIn(secret, all_of_it)

    def test_agent_that_the_person_stops_is_stopped(self):
        ed = self.watched(agent("castle", seconds=90) + "|" + agent("farm", seconds=90) + "|say begun", 'until "agentRunning":["castle: Running the tests","farm: Running the tests"]', 'click "Stop this agent"')
        self.assertEqual([each["name"] for each in self.wait_states(ed, castle="stopped", farm="working")["agents"]], ["farm", "castle"])

    def test_number_grows_only_with_something_new(self):
        ed = self.watched(agent("castle", seconds=90) + "|say begun")
        self.wait_states(ed, castle="working")
        wait_until(lambda: self.looks(ed)[-1][1][0]["agents"][0]["output"] == 1230, 30, "the tokens never came")
        ed.window_input(steps=["wait 60"])
        before = self.looks(ed)
        ed.window_input(steps=["wait 120"])
        after = self.looks(ed)
        self.assertEqual(len(after), len(before), "nothing happened, and the number is another one")
        numbers = [number for number, _ in after]
        self.assertEqual(numbers, sorted(set(numbers)))
        self.assertTrue(all(one[1] != two[1] for one, two in zip(after, after[1:], strict=False)))

    def test_fork_has_no_agent_of_the_first_conversation(self):
        ed = self.watched(agent("castle", seconds=90) + "|" + agent("farm", seconds=1) + "|say begun", 'until "agentLast":"farm ended"', ENDS, *say("/fork"))
        self.wait_states(ed, castle="working", farm="done")
        chats = wait_until(lambda: len(self.looks(ed)[-1][1]) == 2 and self.looks(ed)[-1][1], 20, "the fork never came")
        self.assertEqual([[each["name"] for each in chat["agents"]] for chat in chats], [["castle", "farm"], []])

    def test_agents_that_end_with_the_program_are_stopped(self):
        ed = self.watched(agent("inn", front=True) + "|" + agent("castle", seconds=90) + "|say begun|pause 1|break")
        self.assertEqual(self.wait_states(ed, castle="stopped", inn="done")["state"], "interrupted")


class PanelTest(ModTest):
    """A panel of a mod is a tab: beside the work the first time, and then where the person left it."""
    BOARD = "import editor\nfrom editor import ui\neditor.panel('Board', lambda: ui.button('Here'))\n"
    TAB = "mod:board/Board"

    def setUp(self):
        super().setUp()
        self.write("a.txt", "")
        self.write("b.txt", "")

    def groups(self, state):
        return state["layout"], state["groups"], state["document"]

    def spot(self, state, name):
        return next(item[2:] for item in state["names"] if f"{item[0]}/{item[1]}" == name)

    def test_opens_beside_the_work_and_leaves_the_keyboard(self):
        self.play_remembering("open a.txt", "run agent.focus", "wait 10")
        self.mod("board.py", self.BOARD)
        start, state, names = self.play_remembering("see Board/Here", "state", "open a.txt", "wait 5", "type one", "wait 5", "state", "names")
        self.assertEqual(self.groups(start), ("row[1,2,3]", [["a.txt"], ["agent:1"], [self.TAB]], "agent:1"))
        self.assertEqual((self.groups(state)[2], state["lineText"]), ("a.txt", "one"))
        # About a quarter of the 1260 pixels beside the side bar.
        self.assertAlmostEqual(self.spot(names, "center3/Split Editor Right")[0] - self.spot(names, "center2/Split Editor Right")[0], 318, delta=6)

    def test_column_before_the_file_leaves_the_keyboard_in_it(self):
        self.play_remembering("run agent.focus", "wait 5", "open a.txt", "wait 5", 'drag "center/a.txt" 1500 500', "wait 10")
        ed = self.start()
        ed.window_input(steps=["until center2/a.txt", "click 1400 500", "wait 5", "type one", "wait 5"])
        self.mod("board.py", self.BOARD)
        wait_until(lambda: "Board/Here" in self.names(ed), 20, "the panel never came")
        self.assertIn("center3/a.txt", self.names(ed))
        ed.window_input(steps=["type two", "wait 5"])
        self.assertEqual(ed.read("a.txt").strip(), "onetwo")

    def test_a_click_by_name_goes_where_the_name_is_now(self):
        self.mod("board.py", """
            import editor
            from editor import ui
            at_first, is_aside, was_pressed = None, False, False

            def draw():
                global at_first, is_aside, was_pressed
                at_first = at_first or ui.mouse()
                is_aside = is_aside or ui.mouse() != at_first
                if is_aside:
                    ui.space(0, 60)
                was_pressed = ui.button("Here") or was_pressed
                if was_pressed:
                    ui.button("It was pressed")

            editor.panel("Board", draw)
            """)
        self.play_remembering("see Board/Here", 'click "Board/Here"', "see Board/It was pressed")

    def test_a_click_reaches_what_moves_under_it_once_and_nothing_else(self):
        """Each button jumps away this many frames after the mouse came to it, and another one is at its place then: before the press,
        in the frame of the press, in the one of the release and in the ones after it."""
        self.mod("board.py", """
            import editor
            from editor import ui
            buttons = [{"frames": 0, "pressed": 0, "wrong": 0, "isUnder": False} for _ in range(6)]

            def draw():
                for number, button in enumerate(buttons):
                    x, y = ui.space(0, 1)
                    mouse = ui.mouse()
                    if button["frames"] or (x <= mouse[0] and y <= mouse[1] < y + 28):
                        button["frames"] += 1
                    if button["frames"] > number + 1:
                        button["wrong"] += ui.button(f"Wrong {number}")
                        ui.space(0, 30)
                    button["pressed"] += ui.button(f"{'Close' if button['pressed'] % 2 else 'Open'} {number}")
                    ui.space(0, 12)
                ui.button("Pressed " + " ".join(str(each["pressed"]) for each in buttons))
                ui.button("Wrong ones " + " ".join(str(each["wrong"]) for each in buttons))

            editor.panel("Board", draw)
            """)
        clicks = [f'click "Board/Open {number}"' for number in range(6)]
        names = self.play_remembering("see Board/Open 5", *clicks, "wait 10", "names")[-1]["names"]
        self.assertEqual([item[1] for item in names if item[1].startswith(("Pressed", "Wrong ones"))], ["Pressed 1 1 1 1 1 1", "Wrong ones 0 0 0 0 0 0"])

    def test_a_click_on_what_never_stands_still_says_so(self):
        self.mod("board.py", """
            import editor
            from editor import ui
            frame = 0

            def draw():
                global frame
                frame += 1
                ui.space(0, 60 if frame % 2 else 8)
                ui.button("Here")

            editor.panel("Board", draw)
            """)
        with self.assertRaisesRegex(AssertionError, "the click did not reach Board/Here, which moved each time"):
            self.play_remembering("see Board/Here", 'click "Board/Here"')

    def test_narrow_window_gets_a_tab_behind(self):
        self.mod("board.py", self.BOARD)
        small = "--size", "1000x700", "--set", "appearance.scale=150"
        self.play_remembering("open a.txt", "wait 5", extra=("--set", "mods.start=false"))
        behind, shown = self.play_remembering("see center/Board", "state", "run board/panel/Board", "see Board/Here", "state", extra=small)
        self.assertEqual(self.groups(behind), ("1", [["a.txt", self.TAB]], "a.txt"))
        self.assertEqual(self.groups(shown), ("1", [["a.txt", self.TAB]], self.TAB))

    def test_place_comes_back_after_a_restart(self):
        self.mod("board.py", self.BOARD)
        moved, names = self.play_remembering("open a.txt", "open b.txt", "see Board/Here", 'drag "center2/Board" 400 500', "wait 5", 'drag "##workbench/##group-edge" 900 500', "wait 5", 'click "center2/a.txt"', "wait 5", "state", "names")
        self.assertEqual(self.groups(moved), ("row[1,2]", [[self.TAB], ["a.txt", "b.txt"]], "a.txt"))
        for extra in (), ("--set", "mods.start=false"), ():  # the second one starts without the mod
            state, again = self.play_remembering("wait 20", "state", "names", extra=extra)
            if extra:
                self.assertEqual(self.groups(state), ("1", [["a.txt", "b.txt"]], "a.txt"))
            else:
                self.assertEqual(self.groups(state), self.groups(moved))
                self.assertEqual(self.spot(again, "Board/Here"), self.spot(names, "Board/Here"))
                self.assertEqual(self.spot(again, "center2/b.txt"), self.spot(names, "center2/b.txt"))

    def test_behind_and_closed_stay_so(self):
        self.mod("board.py", self.BOARD)
        self.play_remembering("open a.txt", "open b.txt", "see Board/Here", 'drag "center2/Board" "center/b.txt"', "wait 5", 'click "center/b.txt"', "wait 5")
        behind, closed = self.play_remembering("wait 20", "state", 'click "center/Board"', "see Board/Here", "key ctrl+w", "wait 5", "state")
        self.assertEqual(self.groups(behind), ("1", [["a.txt", self.TAB, "b.txt"]], "b.txt"))
        self.assertEqual(self.groups(closed), ("1", [["a.txt", "b.txt"]], "b.txt"))
        still, shown = self.play_remembering("wait 20", "state", "run board/panel/Board", "see Board/Here", "state")
        self.assertEqual(self.groups(still), self.groups(closed))
        self.assertEqual(self.groups(shown), ("1", [["a.txt", self.TAB, "b.txt"]], self.TAB))

    def test_saved_file_keeps_the_place_and_the_keyboard(self):
        file = self.mod("board.py", self.BOARD)
        self.play_remembering("open a.txt", "see Board/Here", 'drag "center2/Board" 800 900', "wait 5", 'click "center/a.txt"', "wait 5")
        ed = self.start()
        wait_until(lambda: "Board/Here" in self.names(ed), 20, "the panel never came")
        before = ed.window()["panels"]["Board"][0][1:]
        ed.window_input(steps=["until center/a.txt", "click 800 300", "wait 5", "type one"])
        file.write_text(self.BOARD.replace("Here", "Newer"), encoding="utf-8")
        wait_until(lambda: "Board/Newer" in self.names(ed), 20, "the new version never came")
        ed.window_input(steps=["type two", "wait 5"])
        after = ed.window()["panels"]["Board"][0][1:]
        self.assertEqual((after[1], ed.read("a.txt").strip()), (before[1], "onetwo"))

    def test_panel_in_a_window_of_its_own_works_there_and_comes_back(self):
        file = self.mod("board.py", self.BOARD.replace("ui.button('Here')", "ui.button('Here') and print('pressed')"))
        moved, = self.play_remembering("open a.txt", "see Board/Here", 'click "center2/Board"', "run view.move-new-window", "wait 10", 'click "Board/Here"', "until pressed", "state", "wait 90")
        self.assertEqual(self.groups(moved), ("1", [["a.txt"], [self.TAB]], self.TAB))
        ed = self.start()
        wait_until(lambda: "Board/Here" in self.names(ed), 20, "the panel never came")
        file.write_text(self.BOARD.replace("Here", "Newer"), encoding="utf-8")
        wait_until(lambda: "Board/Newer" in self.names(ed), 20, "the new version never came")
        ed.window_input(steps=["wait 90"])
        ed.call("close")
        again, closed, shown = self.play_remembering("see Board/Newer", "wait 5", "state", "run view.close-window", "wait 5", "state", "run board/panel/Board", "see Board/Newer", "state")
        self.assertEqual((self.groups(again)[:2], again["tabWindows"]), (self.groups(moved)[:2], moved["tabWindows"]))
        self.assertEqual((self.groups(closed), closed["tabWindows"]), (("1", [["a.txt"]], "a.txt"), []))
        self.assertEqual((self.groups(shown), shown["tabWindows"]), (("row[1,2]", [["a.txt"], [self.TAB]], "a.txt"), []))

    def test_turned_off_leaves_no_column_and_comes_back_in_it(self):
        self.mod("board.py", self.BOARD)
        steps = ("open a.txt", "see Board/Here", "run tools.plugins", "see center/board", 'click "center/board"', "see Turn off", "state", "names", 'click "center/Turn off:2"', "until board turned off", "wait 5", "state", 'click "center/Turn on:2"', "see Board/Here", "state", "names")
        before, names, off, after, again = self.play_remembering(*steps)
        self.assertEqual(self.groups(before)[:2], ("row[1,2]", [["a.txt", "Plugins"], [self.TAB]]))
        self.assertEqual(self.groups(off)[:2], ("1", [["a.txt", "Plugins"]]))
        self.assertEqual(self.groups(after), self.groups(before))
        self.assertEqual(self.spot(again, "Board/Here"), self.spot(names, "Board/Here"))

    def test_floating_panel_has_no_tab(self):
        self.mod("board.py", self.BOARD.replace("ui.button('Here'))", "ui.button('Here'), floating=True)"))
        shown, hidden, names = self.play_remembering("open a.txt", "see Board/Here", "state", "run board/panel/Board", "wait 5", "state", "names")
        self.assertEqual([self.groups(state) for state in (shown, hidden)], [("1", [["a.txt"]], "a.txt")] * 2)
        self.assertNotIn("Board", [item[0] for item in names["names"]])

    def test_files_open_beside_the_panel_and_its_buttons_work_with_them(self):
        self.mod("board.py", """
            import editor
            from editor import ui

            def draw():
                if ui.button("Which"):
                    print("in front", editor.document().path)

            editor.panel("Board", draw)
        """)
        state = self.play_remembering("open a.txt", "see Board/Which", 'click "Board/Which"', "until in front a.txt", "open b.txt", "wait 5", "state")[0]
        self.assertEqual(self.groups(state), ("row[1,2]", [["a.txt", "b.txt"], [self.TAB]], "b.txt"))


class DocumentTest(ModTest):
    def test_change_is_one_step_of_undo(self):
        self.write("a.txt", "ação one\ntwo\n")
        self.mod("words.py", """
            import editor

            def change():
                document = editor.document()
                document.anchor, document.cursor = (1, 1), (1, 1)
                document.anchor = (1, 1)
                document.cursor = (1, 5)
                print("place", document.anchor, document.cursor, document.language)

            def select():
                document = editor.document()
                document.cursor = (1, 5)
                document.anchor = (1, 1)
                print("selected", document.selection, document.anchor, document.cursor)
                document.selection = "ACTION"

            def whole():
                document = editor.document()
                document.text = document.text + "three\\n"

            editor.command("words.change", "Change", change)
            editor.command("words.select", "Select", select)
            editor.command("words.whole", "Whole", whole)
            editor.on("selection", lambda path: print("moved in", path))
        """)
        ed = self.start()
        self.wait_mod(ed, "words", state="running")
        ed.open(path="a.txt")
        self.assertIn("place (1, 5) (1, 5) ", str(ed.command("words.change")["messages"]))
        self.assertIn("selected ação (1, 1) (1, 5)", str(ed.command("words.select")["messages"]))
        self.assertEqual(ed.read("a.txt"), "ACTION one\ntwo\n\n")
        self.assertEqual(ed.status()["undo"], "Change by words")
        self.wait_said(ed, "moved in a.txt")
        ed.command("words.whole")
        self.assertEqual(ed.read("a.txt"), "ACTION one\ntwo\nthree\n\n")
        ed.undo(), ed.undo()
        self.assertEqual(ed.read("a.txt"), "ação one\ntwo\n\n")
        self.assertNotIn("error", self.named(ed, "words"))

    def test_operations_with_several_frames(self):
        self.write("a.txt", "one\n"), self.write("b.txt", "two\n")
        self.mod("ask.py", """
            import editor

            def now():
                print("in front", editor.call("status")["document"])
                try:
                    editor.call("files")
                except editor.Error as error:
                    print("refused:", error)
                editor.call("files", then=lambda answer: print("files", sorted(answer["files"])))
                print("open gives", editor.call("open", path="b.txt")["document"])
                editor.call("command", id="view.bottom")

            editor.command("ask.now", "Ask", now)
        """)
        ed = self.start()
        self.wait_mod(ed, "ask", state="running")
        ed.command("ask.now")
        self.wait_said(ed, "files ['a.txt', 'b.txt']")
        said = str(ed.log(limit=500)["messages"])
        for text in ("in front None", "refused: files takes several frames. Pass then=", "open gives b.txt"):
            self.assertIn(text, said)
        self.assertIn("bottom/Output", self.names(ed))


class ReloadTest(ModTest):
    def test_state_survives_and_the_old_version_leaves(self):
        code = """
            import editor
            from editor import ui
            editor.state["runs"] = editor.state.get("runs", 0) + 1
            print("run", editor.state["runs"], editor.theme["panel"])
            editor.theme["panel"] = "#402030"
            editor.command("a.first", "First", lambda: None)
            editor.panel("First panel", lambda: ui.button("One"))
            editor.on("unload", lambda: print("the first one ends"))
        """
        file = self.mod("a.py", code)
        ed = self.start()
        self.wait_said(ed, "run 1 #191a1b")
        self.assertIn("First panel/One", self.names(ed))
        start = time.monotonic()
        file.write_text("import editor\nprint('run', editor.state['runs'] + 1, editor.theme['panel'])\neditor.command('a.second', 'Second', print)\n", encoding="utf-8")
        self.wait_said(ed, "run 2")
        self.assertLess(time.monotonic() - start, 1.5)
        mod = self.wait_mod(ed, "a", state="running")
        self.assertEqual((mod["commands"], mod["panels"]), (["a.second"], []))
        self.wait_said(ed, "the first one ends")
        self.assertNotIn("First panel/One", self.names(ed))
        with self.assertRaises(nexteditor.EditorError):
            ed.command("a.first")
        file.write_text("import editor\nprint('panel is', editor.theme['panel'])\n", encoding="utf-8")
        self.wait_said(ed, "panel is #191a1b")
        file.unlink()
        wait_until(lambda: ed.mods() == [], 10, "the mod did not leave with its file")

    def test_error_keeps_the_old_version_and_names_the_line(self):
        good = "import editor\neditor.command('b.hello', 'Hello', lambda: print('still here'))\n"
        file = self.mod("b.py", good)
        ed = self.start()
        self.wait_mod(ed, "b", state="running")
        for broken, line, text in (("import editor\n\ndef draw(:\n", 3, "SyntaxError"), (good + "editor.command('c', 'C', missing)\n", 3, "NameError: name 'missing' is not defined"),
                                   ("import editor\neditor.on('never', print)\n", 2, "There is no event never")):
            with self.subTest(text):
                file.write_text(broken, encoding="utf-8")
                mod = self.wait_mod(ed, "b", error=text)
                self.assertTrue(mod["error"].startswith(f"{file.as_posix()}:{line}: "), mod["error"])
                self.assertEqual((mod["state"], mod["runsVersionOfBefore"], mod["commands"]), ("running", True, ["b.hello"]))
                self.assertIn("still here", str(ed.command("b.hello")["messages"]))
                self.wait_said(ed, f"({file.as_posix()}:{line})")
        ed.window_input(steps=["wait 1"])
        file.write_text(good, encoding="utf-8")
        wait_until(lambda: "error" not in self.named(ed, "b"), 10, "the error stayed")

    def test_page_shows_the_error_and_opens_the_line(self):
        file = self.mod("c.py", "x = 1\ny = 2\nraise ValueError('of mine')\n")
        # Steps, because the page of the plugins is only for the person.
        state = self.play_remembering("run tools.plugins", "see center/c", 'click "center/c"', "see center/Open code", 'click "center/Open code"', "wait 10", "state")[-1]
        self.assertEqual((state["document"], state["line"]), (file.as_posix(), 3))
        self.assertEqual(state["firstProblem"], "ValueError: of mine")


class SafetyTest(ModTest):
    def test_error_in_a_callback_stops_only_it(self):
        self.mod("d.py", """
            import editor
            from editor import ui

            def draw():
                ui._editor.ui_begin_child("open", 0, 0)
                ui.button("Before")
                nothing.here

            editor.panel("Breaks", draw)
            editor.panel("Works", lambda: ui.button("Fine"))
            editor.on("frame", lambda: 1 / 0)
            editor.command("d.exit", "Exit", lambda: exit_now())

            def exit_now():
                raise SystemExit
        """)
        ed = self.start()
        mod = self.wait_mod(ed, "d", error="ZeroDivisionError")
        self.assertEqual(mod["state"], "running")
        time.sleep(0.5)
        said = [line for line in ed.log(limit=500)["messages"] if "ERROR" in line]
        self.assertEqual(len(said), 2, said)
        self.assertIn("d.py:8: NameError", str(said))
        self.assertIn("Breaks/Open code", self.names(ed))
        ed.command("d/panel/Works")  # the tab behind it
        self.assertIn("Works/Fine", self.names(ed))
        self.assertIn("SystemExit", str(ed.command("d.exit")["messages"]))
        self.assertEqual(ed.status()["project"], "folder")

    def check_ends(self, body, seconds=8):
        file = self.mod("loop.py", f"import time\nimport editor\n\ndef run():\n{textwrap.indent(textwrap.dedent(body).strip(), '    ')}\n\neditor.command('loop.run', 'Run', run)\neditor.panel('Loop', lambda: None)\n")
        ed = self.start()
        self.wait_mod(ed, "loop", state="running")
        start = time.monotonic()
        ed.command("loop.run")
        self.assertLess(time.monotonic() - start, seconds)
        mod = self.wait_mod(ed, "loop", state="failed", error="It did not come back in 2 s")
        self.assertRegex(mod["error"], r"loop.py:\d+: ", ed.log(limit=500))
        self.assertEqual((mod["commands"], mod["panels"]), ([], []))
        file.write_text("import editor\nprint('mended')\n", encoding="utf-8")
        self.wait_said(ed, "mended")
        self.assertNotIn("error", self.wait_mod(ed, "loop", state="running"))

    def test_endless_loop_is_ended(self):
        self.check_ends("""
            while True:
                pass
        """)

    def test_sleep_is_ended(self):
        self.check_ends("time.sleep(600)")

    def test_loop_that_catches_everything_is_ended(self):
        self.check_ends("""
            while True:
                try:
                    time.sleep(0.001)
                except:
                    pass
        """)

    def test_wrong_values_are_errors_of_the_mod(self):
        calls = ("ui.text_at(float('nan'), 0, 'x')", "ui.rect(0, 0, 9, 9, 'nothing')", "ui.rect(0, 0, 9, 9, '#12')", "ui.button('no panel')", "ui.text_at(0, 0, 'x', size=[])", "ui.image_at(0, 0, 'none.png')",
                 "editor.call('code', path='../x')", "editor.call('code', wrong=1)", "editor.document().text")
        lines = "\n".join(f"tried(lambda: {call})" for call in calls)
        self.mod("e.py", "import editor\nfrom editor import ui\n\ndef tried(call):\n    try:\n        call()\n        print('no error')\n    except (editor.Error, AttributeError) as error:\n        print('told:', error)\n\n"
                         f"def frame():\n{textwrap.indent(lines, '    ')}\n    raise ValueError('end')\n\neditor.on('frame', frame)\ntry:\n    ui.text('too early')\nexcept editor.Error as error:\n    print('early:', error)\n")
        ed = self.start()
        self.wait_mod(ed, "e", error="ValueError: end")
        said = str(ed.log(limit=500)["messages"])
        self.assertNotIn("no error", said)
        self.assertEqual(said.count("told:"), len(calls), said)
        self.assertIn("early: ui draws only inside of a panel", said)

    def test_thread_can_print_and_not_draw(self):
        self.mod("f.py", """
            import threading
            import editor

            def work():
                print("from the thread")
                try:
                    editor.call("status")
                except editor.Error as error:
                    print("thread:", error)

            threading.Thread(target=work, daemon=True).start()
        """)
        ed = self.start()
        self.wait_said(ed, "from the thread")
        self.wait_said(ed, "thread: Only the thread of the window")


class PermissionTest(ModTest):
    def test_mod_of_the_folder_waits_for_the_person(self):
        self.write(".nexteditor/mods/team.py", "print('team runs')\n")
        ed = self.start()
        self.assertEqual(self.wait_mod(ed, "team")["state"], "waiting")
        self.wait_said(ed, "team waits for you to allow it")
        ed.command("mods.reload")
        self.assertEqual(self.named(ed, "team")["state"], "waiting")
        ed.command("tools.plugins")
        with self.assertRaises(nexteditor.EditorError):
            ed.window_input(steps=['click "Allow and start"'])
        ed.close()
        # The steps stand for the person, and the answer stays for the next time.
        state = self.play_remembering("run tools.plugins", "see Allow and start", 'click "Allow and start"', "until team is running", "state")[-1]
        self.assertIn("team runs", state["lines"])
        ed = self.start()
        self.wait_said(ed, "team runs")

    def test_turned_off_stays_off(self):
        self.mod("g.py", "print('g runs')\n")
        self.play_remembering("run tools.plugins", "see Turn off", 'click "Turn off"', "until g turned off")
        ed = self.start()
        self.assertEqual(self.wait_mod(ed, "g")["state"], "off")

    def test_setting_leaves_them_stopped(self):
        self.mod("h.py", "print('h runs')\n")
        ed = self.start("--set", "mods.start=false")
        self.assertEqual(self.wait_mod(ed, "h")["state"], "off")

    def test_after_a_crash_they_wait(self):
        self.mod("k.py", "print('k runs')\n")
        crash = self.place / "crash"
        crash.mkdir()
        (crash / "crash.txt").write_text("What:    on purpose\nWhere:   nowhere\n", encoding="utf-8")
        ed = self.start("--after-crash", str(crash))
        self.wait_said(ed, "The editor closed by an error, so the mods wait")
        self.assertEqual(self.wait_mod(ed, "k")["state"], "off")
        ed.window_input(steps=["wait 1"])
        self.assertNotIn("k runs", str(ed.log(limit=500)["messages"]))

    def test_hidden_editor_without_a_store_has_no_mods_of_the_user(self):
        ed = self.start(remembers=False)
        self.assertEqual(ed.mods(), [])


if __name__ == "__main__":
    unittest.main()
