"""Checks the files that open a project, *.next-workspace and *.code-workspace, and their type in Windows. Nothing here changes the
type of the real user.

Build first (zig build), then: python -m unittest test_workspace_files.py
"""
import contextlib
import json
import os
import subprocess
import unittest

from editor import (
    PROGRAM,
    FolderTest,
    command,
    connect,
    nexteditor,
    on_windows,
    wait_until,
)

if os.name == "nt":
    import winreg

KEY = "Software\\NextEditorTestWorkspaces"
BROKEN = 2  # what the editor returns for what it cannot open


def delete(key):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, 0, winreg.KEY_ALL_ACCESS) as opened:
            while winreg.QueryInfoKey(opened)[0]:
                delete(key + "\\" + winreg.EnumKey(opened, 0))
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
    except FileNotFoundError:
        pass


def close(editor):
    with contextlib.suppress(nexteditor.EditorGone):  # it can be gone before it answers
        editor.command("file.exit")
    editor.disconnect()


class WorkspaceTest(FolderTest):
    """The project is "folder", and its workspace files are beside it."""
    def workspace(self, content, name="project.next-workspace"):
        file = self.place / name
        file.write_text(content if isinstance(content, str) else json.dumps(content, ensure_ascii=False), encoding="utf-8")
        return file

    def begin(self, target, *extra):
        """An editor that stays open with what the person named."""
        process = subprocess.Popen(command(folder=target, extra=["--settings", str(self.store), *extra]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self), process

    def end(self, editor, process):
        close(editor)
        process.wait(30)

    def folder_of(self, target):
        editor, process = self.begin(target)
        folder = editor.status()["folder"]
        self.end(editor, process)
        return os.path.normcase(os.path.normpath(folder))

    def refusal(self, target):
        done = subprocess.run(command(folder=target), capture_output=True, encoding="utf-8", timeout=60, check=False)
        self.assertEqual(done.returncode, BROKEN)
        return done.stdout

    def values(self, editor):
        return {each["id"]: each["value"] for section in editor.settings(search="").values() for each in section}

    def logged(self):
        return "\n".join(file.read_text(encoding="utf-8", errors="replace") for file in (self.store / "reports").rglob("*") if file.is_file())


class OpenTest(WorkspaceTest):
    def test_a_path_counts_from_the_file_or_is_whole(self):
        odd = self.place / "Preços e ações"
        odd.mkdir()
        for path, folder in (("folder", self.folder), (str(self.folder), self.folder), ("Preços e ações", odd), ("./folder/", self.folder)):
            for ending in ("next", "code"):
                with self.subTest(path=path, ending=ending):
                    file = self.workspace({"folders": [{"path": path}], "settings": {}}, f"Espaço novo.{ending}-workspace")
                    self.assertEqual(self.folder_of(file), os.path.normcase(str(folder)))

    def test_comments_as_vs_code_writes_them_are_read(self):
        file = self.workspace('{\n    // the project\n    "folders": [{"path": "folder",},],\n}')
        self.assertEqual(self.folder_of(file), os.path.normcase(str(self.folder)))

    def test_a_file_that_cannot_be_used_says_why(self):
        self.assertIn("gone is missing", self.refusal(self.workspace({"folders": [{"path": "gone"}]})))
        self.assertIn("project.next-workspace cannot be opened", self.refusal(self.workspace('{"folders": [')))
        self.assertIn("names no folder", self.refusal(self.workspace({"folders": []})))
        self.assertIn("no path on this computer", self.refusal(self.workspace({"folders": [{"uri": "vscode-remote://other/home"}]})))
        self.assertIn("the file is not there", self.refusal(self.place / "none.next-workspace"))

    def test_the_first_of_several_folders_opens_and_a_notice_names_the_others(self):
        file = self.workspace({"folders": [{"path": "folder"}, {"path": "../second"}, {"uri": "vscode-remote://third"}]})
        editor, _ = self.begin(file)
        self.assertTrue(os.path.samefile(editor.status()["folder"], self.folder))
        said = json.dumps(editor.log())
        self.assertIn("these are not: ../second, vscode-remote://third", said)

    def test_the_second_time_goes_to_the_window_that_is_open(self):
        file = self.workspace({"folders": [{"path": "folder"}]})
        _, first = self.begin(self.folder)
        # As a window that the updater brings back: it is the only one of its folder, although nobody sees it.
        done = subprocess.run(command(folder=file, extra=["--settings", str(self.store), "--ready", "NextEditorTestWorkspace"]), capture_output=True, timeout=60, check=False)
        self.assertEqual(done.returncode, 0)
        self.assertIsNone(first.poll())

    def test_a_click_in_the_tree_shows_the_text_and_offers_the_project(self):
        project = self.folder / "inner"
        project.mkdir()
        self.write("inner.next-workspace", json.dumps({"folders": [{"path": "inner"}]}))
        self.play_remembering('see side/inner.next-workspace', 'click "side/inner.next-workspace"', 'until "document":"inner.next-workspace"', "see Open Project", 'click "Open Project"', "wait 60")

        def opened():
            try:
                return nexteditor.connect(folder=str(project), client="Test")
            except nexteditor.EditorError:
                return None
        editor = wait_until(opened, 60, "the project never opened")
        close(editor)
        wait_until(lambda: editor.process not in nexteditor.processes(), 30, "the project never closed")

    def test_one_that_cannot_be_used_leaves_the_window_open(self):
        self.write("gone.next-workspace", '{"folders": [{"path": "gone"}]}')
        state = self.play("open gone.next-workspace", "see Open Project", 'click "Open Project"', "wait 20", "state")[-1]
        self.assertIn("gone is missing", state["log"])


class SettingsTest(WorkspaceTest):
    def test_they_count_over_the_user_and_below_the_folder(self):
        self.store.mkdir()
        (self.store / "settings.json").write_text('{"code.text-size": 11, "code.indent": 3, "terminal.text-size": 12}', encoding="utf-8")
        self.write(".nexteditor/settings.json", '{"code.indent": 8}')
        file = self.workspace({"folders": [{"path": "folder"}], "settings": {"code.text-size": 19, "code.indent": 2, "no.such": 1}})
        editor, process = self.begin(file)
        values = self.values(editor)
        self.assertEqual((values["code.text-size"], values["code.indent"], values["terminal.text-size"]), (19, 8, 12))
        self.end(editor, process)
        editor, process = self.begin(self.folder)  # the project has them again when it opens without the file
        self.assertEqual(self.values(editor)["code.text-size"], 19)
        self.end(editor, process)
        file.unlink()
        editor, process = self.begin(self.folder)
        self.assertEqual(self.values(editor)["code.text-size"], 11)
        self.end(editor, process)
        self.assertEqual(json.loads((self.store / "settings.json").read_text(encoding="utf-8")), {"code.text-size": 11, "code.indent": 3, "terminal.text-size": 12})

    def test_what_counts_only_from_the_user_is_refused_and_logged(self):
        before, process = self.begin(self.folder)
        usual = self.values(before)
        self.end(before, process)
        refused = {"agent.guard": False, "remote.enabled": False, "terminal.shell": "Git Bash"}
        editor, _ = self.begin(self.workspace({"folders": [{"path": "folder"}], "settings": refused}))
        now = self.values(editor)
        for name in refused:
            self.assertEqual(now.get(name), usual.get(name), name)
            wait_until(lambda name=name: f"project.next-workspace: {name} counts only from the settings of the user" in self.logged(), 10, f"{name} is not in the log")

    def test_those_of_vs_code_are_translated_and_the_rest_is_left_out(self):
        file = self.workspace({"folders": [{"path": "folder"}], "settings": {"editor.fontSize": 17, "editor.tabSize": 2, "git.confirmSync": False}, "tasks": {"tasks": []}}, "project.code-workspace")
        plain, process = self.begin(self.folder)
        usual = self.values(plain)
        self.end(plain, process)
        editor, _ = self.begin(file)
        now = self.values(editor)
        self.assertEqual({name for name in now if now[name] != usual[name]}, {"code.text-size", "code.indent"})
        self.assertEqual((now["code.text-size"], now["code.indent"]), (17, 2))


class SaveTest(WorkspaceTest):
    def test_it_goes_beside_the_project_with_its_name_and_its_settings(self):
        source = self.workspace({"folders": [{"path": "folder"}], "settings": {"editor.fontSize": 17}}, "other.code-workspace")
        editor, process = self.begin(source)
        editor.command("file.save-workspace")
        made = self.place / "folder.next-workspace"
        wait_until(made.exists, 20, "no file came")
        self.assertEqual(json.loads(made.read_text(encoding="utf-8")), {"folders": [{"path": "folder"}], "settings": {"code.text-size": 17}})
        self.end(editor, process)
        self.assertEqual(self.folder_of(made), os.path.normcase(str(self.folder)))


@on_windows
class TypeTest(unittest.TestCase):
    def setUp(self):
        delete(KEY)
        self.addCleanup(delete, KEY)

    def run_action(self, action):
        subprocess.run([str(PROGRAM), action, "--classes", KEY], check=True, capture_output=True, timeout=30)

    def value(self, key):
        try:
            return winreg.QueryValue(winreg.HKEY_CURRENT_USER, f"{KEY}\\{key}")
        except FileNotFoundError:
            return None

    def test_the_type_comes_and_goes_with_the_menu(self):
        self.run_action("--register")
        self.assertEqual(self.value(".next-workspace"), "NextEditor.Workspace")
        self.assertEqual(self.value("NextEditor.Workspace\\shell\\open\\command").lower(), f'"{PROGRAM}" "%1"'.lower())
        self.assertTrue(os.path.isfile(self.value("NextEditor.Workspace\\DefaultIcon")))
        self.assertIsNone(self.value(".code-workspace"), "it took the files of VS Code")
        self.run_action("--unregister")
        self.assertIsNone(self.value(".next-workspace"))
        self.assertIsNone(self.value("NextEditor.Workspace"))


@on_windows
class OlderRegistrationTest(WorkspaceTest):
    def test_who_registered_before_gets_the_type_without_a_question(self):
        delete(KEY)
        self.addCleanup(delete, KEY)
        subprocess.run([str(PROGRAM), "--register", "--classes", KEY], check=True, capture_output=True, timeout=30)
        for key in (".next-workspace", "NextEditor.Workspace"):
            delete(f"{KEY}\\{key}")
        state = self.play_remembering("wait 200", "names", extra=["--classes", KEY])[-1]
        self.assertFalse(any(where == "Open NextEditor from a terminal" for where, *_ in state["names"]))
        self.assertEqual(winreg.QueryValue(winreg.HKEY_CURRENT_USER, f"{KEY}\\.next-workspace"), "NextEditor.Workspace")


if __name__ == "__main__":
    unittest.main()
