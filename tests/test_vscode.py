"""Checks the command Import Settings from VS Code, with a VS Code of its own: nothing of the real one is read.

Build first (zig build), then: python -m unittest test_vscode.py
"""
import json
import os
import unittest

from editor import FolderTest

RUN = "run tools.import-vscode", "wait 5"
SETTINGS = """{
    // VS Code writes comments, and commas before the end
    "window.zoomLevel": 1,
    "editor.fontSize": 16,
    "editor.lineHeight": 1.5,
    "editor.tabSize": 2,
    "editor.minimap.enabled": false,
    "editor.quickSuggestions": {"other": "off", "comments": "on"},
    "terminal.integrated.fontSize": 12,
    "terminal.integrated.defaultProfile.windows": "Ubuntu (WSL)",
    "git.confirmSync": false, /* not of an editor */
    "workbench.colorTheme": "%s",
}
"""


class ImportTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.store.mkdir()
        self.code = self.place / "appdata/Code/User"
        self.code.mkdir(parents=True)
        home = self.place / "home"
        theme = home / ".vscode/extensions/someone.test-theme-1.0.0"
        (theme / "themes").mkdir(parents=True)
        (theme / "package.json").write_text('{"contributes": {"themes": [{"label": "%label%", "uiTheme": "vs-dark", "path": "./themes/test.json"}]}}', encoding="utf-8")
        (theme / "package.nls.json").write_text('{"label": "Test Theme"}', encoding="utf-8")
        (theme / "themes/test.json").write_text('{"include": "./base.json", // over the base\n "colors": {"editor.background": "#102030", "list.hoverBackground": "#FFFFFF80",}}', encoding="utf-8")
        (theme / "themes/base.json").write_text('{"colors": {"sideBar.background": "#000000", "editor.background": "#ffffff", "foreground": "#abc"}}', encoding="utf-8")
        before = dict(os.environ)
        self.addCleanup(lambda: (os.environ.clear(), os.environ.update(before)))
        os.environ.update(APPDATA=str(self.place / "appdata"), XDG_CONFIG_HOME=str(self.place / "appdata"), USERPROFILE=str(home), HOME=str(home), LOCALAPPDATA=str(self.place / "none"), ProgramFiles=str(self.place / "none"))

    def settings(self):
        return json.loads((self.store / "settings.json").read_text(encoding="utf-8"))

    def imported(self, theme):
        (self.code / "settings.json").write_text(SETTINGS % theme, encoding="utf-8")
        self.play_remembering(*RUN)
        return self.settings()

    def test_settings_become_those_of_here(self):
        self.assertEqual(self.imported("Test Theme"), {
            "appearance.scale": 120,  # one step of zoom is 20 percent
            "code.text-size": 16,
            "code.line-height": 150,  # 1.5 times the text
            "code.indent": 2,
            "code.minimap": False,
            "code.suggestions": False,
            "terminal.text-size": 12,
            "terminal.shell": "WSL",
        })

    def test_theme_becomes_a_mod_with_the_included_colors_below(self):
        self.imported("Test Theme")
        mod = (self.store / "mods/vscode_theme.py").read_text(encoding="utf-8")
        for line in ('"background": "#102030"', '"panel": "#000000"', '"hover": "#808080"', '"text": "#aabbcc"', '"accent": "#aabbcc"'):
            self.assertIn(line, mod)
        self.assertNotIn('"title"', mod)  # the theme does not have it, so the editor keeps its own

    def test_default_line_is_the_one_of_vs_code_in_whole_pixels(self):
        (self.code / "settings.json").write_text('{"editor.lineHeight": 0, "workbench.colorTheme": "Missing Theme"}', encoding="utf-8")
        self.play_remembering(*RUN)
        # 14 times 1.35 is 18.9, which VS Code rounds to 19, and here 136 percent reaches it.
        self.assertEqual(self.settings(), {"code.line-height": 136})

    def test_theme_that_is_not_found_writes_no_mod(self):
        self.assertEqual(self.imported("Missing Theme")["code.indent"], 2)
        self.assertFalse((self.store / "mods").exists())

    def test_settings_of_vs_code_that_cannot_be_read_change_nothing(self):
        (self.code / "settings.json").write_text('{"editor.fontSize": ', encoding="utf-8")
        (self.store / "settings.json").write_text('{"code.text-size": 20}', encoding="utf-8")
        self.play_remembering(*RUN)
        self.assertEqual(self.settings(), {"code.text-size": 20})


if __name__ == "__main__":
    unittest.main()
