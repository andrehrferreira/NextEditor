"""Checks the text of a file without a window: its colors, its functions, and that saving changes only what was typed.
It builds only a part of src/code, not the editor.

Run from this folder: python -m unittest test_code.py
"""
import json
import os
import shutil
import subprocess
import unittest

from test_rulebook import ROOT, build

PLACE = ROOT / f"zig-out/tests/code-{os.getpid()}"  # each class runs in a process of its own, at the same time as the others
PROBE = PLACE / "probe.exe"
SOURCES = ["tests/code_probe.cpp", "src/code/text_buffer.cpp", "src/code/syntax.cpp", "src/code/languages.cpp", "src/settings/settings.cpp",
           "src/platform/files.cpp", "src/platform/json_text.cpp"]
KINDS = ["text", "keyword", "constant", "function", "number", "string", "comment", "directive", "control", "type", "variable", "attribute", "tag", "escape", "fixed", "mark"]


def setUpModule():
    PLACE.mkdir(parents=True, exist_ok=True)
    build(PROBE, SOURCES)


def tearDownModule():
    shutil.rmtree(PLACE)


def ask(*arguments, text):
    done = subprocess.run([PROBE, *arguments], input=text.encode(), capture_output=True, check=True, timeout=60)
    return json.loads(done.stdout.decode())


def colors(name, text):
    """The parts of each line with their kind, without the spaces and signs."""
    return [[(part.strip(), KINDS[kind]) for part, kind in line if kind] for line in ask("colors", name, text=text)]


class ColorTest(unittest.TestCase):
    def assert_colors(self, name, text, *lines):
        self.assertEqual(colors(name, text), [list(line) for line in lines])

    def test_every_part_of_a_line_is_there(self):
        sources = [*ROOT.glob("src/code/*.cpp"), *ROOT.glob("tests/*.py"), *ROOT.glob("docs/*.md"), *ROOT.glob("settings/*.json"), ROOT / "scripts/check.sh", ROOT / "build.zig"]
        for file in sources:
            text = file.read_text(encoding="utf-8")
            with self.subTest(file=file.name):
                self.assertEqual("\n".join("".join(part for part, _ in line) for line in ask("colors", file.name, text=text)), text.replace("\t", "    "))

    def test_cpp(self):
        self.assert_colors("a.cpp", '#include <map>\nconst int a = 1\'000; /* one\ntwo */ return Run("a\\n", Size);\nauto s = R"(a "b"\nc)" + MAX;',
                           [("#include", "directive"), ("<map>", "string")],
                           [("const", "constant"), ("int", "keyword"), ("a", "variable"), ("1'000", "number"), ("/* one", "comment")],
                           [("two */", "comment"), ("return", "control"), ("Run", "function"), ('"a', "string"), ("\\n", "escape"), ('"', "string"), ("Size", "type")],
                           [("auto", "keyword"), ("s", "variable"), ('R"(a "b"', "string")],
                           [('c)"', "string"), ("MAX", "fixed")])

    def test_python(self):
        self.assert_colors("a.py", '@cached\ndef go(x): # it\'s\n    """a\n    "b" """ if x else None',
                           [("@cached", "function")], [("def", "keyword"), ("go", "function"), ("x", "variable"), ("# it's", "comment")], [('"""a', "string")],
                           [('"b" """', "string"), ("if", "control"), ("x", "variable"), ("else", "control"), ("None", "constant")])

    def test_script(self):
        self.assert_colors("a.ts", 'let a = b / 2 / c;\nx.replace(/["\']/g, `one\ntwo`);',
                           [("let", "keyword"), ("a", "variable"), ("b", "variable"), ("2", "number"), ("c", "variable")],
                           [("x", "variable"), ("replace", "function"), ("/[\"']/g", "string"), ("`one", "string")], [("two`", "string")])

    def test_rust_lifetime_is_no_string(self):
        self.assert_colors("a.rs", "fn a<'b>(c: &'b str) { 'x' }", [("fn", "keyword"), ("a", "variable"), ("'b", "type"), ("c", "variable"), ("'b", "type"), ("str", "type"), ("'x'", "string")])

    def test_zig(self):
        self.assert_colors("a.zig", 'const a = @import("b"); // c\n\\\\ "d', [("const", "constant"), ("a", "variable"), ("@import", "function"), ('"b"', "string"), ("// c", "comment")], [('\\\\ "d', "string")])

    def test_json_and_yaml_have_keys(self):
        self.assert_colors("a.json", '{"a": "b", "c": [1, true]}', [('"a"', "tag"), ('"b"', "string"), ('"c"', "tag"), ("1", "number"), ("true", "constant")])
        self.assert_colors("a.yml", "- name: a#b # c\n  on: true", [("name", "tag"), ("a", "string"), ("b", "string"), ("# c", "comment")], [("on", "tag"), ("true", "constant")])
        self.assert_colors("a.toml", '[a.b]\nc-d = "e" # f', [("[a.b]", "type")], [("c-d", "attribute"), ('"e"', "string"), ("# f", "comment")])

    def test_html_holds_a_script_and_a_style(self):
        self.assert_colors("a.html", '<p class="a">b &amp; c</p>\n<script>\nif (a) b();\n</script><style>.a { color: red; }</style>',
                           [("p", "tag"), ("class", "attribute"), ('"a"', "string"), ("&amp;", "keyword"), ("p", "tag")], [("script", "tag")],
                           [("if", "control"), ("a", "variable"), ("b", "function")],
                           [("script", "tag"), ("style", "tag"), (".a", "escape"), ("color", "attribute"), ("red", "string"), ("style", "tag")])

    def test_css(self):
        self.assert_colors("a.css", "@media (x) { a:hover,\n.b { margin: 0 2px;\ncolor: #fff } }",
                           [("@media", "control"), ("x", "string"), ("a:hover,", "escape")], [(".b", "escape"), ("margin", "attribute"), ("0", "number"), ("2px", "number")],
                           [("color", "attribute"), ("#fff", "string")])

    def test_markdown_colors_its_code(self):
        self.assert_colors("a.md", "# A\n- b `c` [d](e)\n```cpp\nint a;\n```\nit's", [("# A", "fixed")], [("-", "mark"), ("`c`", "fixed"), ("d", "string")], [], [("int", "keyword"), ("a", "variable")], [], [])

    def test_shells(self):
        self.assert_colors("a.sh", 'if [ -f "$A" ]; then echo $B#c | grep -v x; fi # d',
                           [("if", "control"), ("-f", "constant"), ('"$A"', "string"), ("then", "control"), ("echo", "function"), ("$B", "variable"), ("grep", "function"), ("-v", "constant"), ("fi", "control"), ("# d", "comment")])
        self.assert_colors("a.ps1", "Get-Item $a -Force\nForEach <# b\nc #> d", [("Get-Item", "function"), ("$a", "variable"), ("-Force", "constant")], [("ForEach", "control"), ("<# b", "comment")], [("c #>", "comment")])

    def test_sql_ignores_the_case(self):
        self.assert_colors("a.sql", "Select a FROM b WHERE c = 'it''s' -- d", [("Select", "keyword"), ("FROM", "keyword"), ("WHERE", "keyword"), ("'it''s'", "string"), ("-- d", "comment")])

    def test_other_files_have_no_colors(self):
        self.assert_colors("a.txt", 'if "a" // b', [])


class TextTest(unittest.TestCase):
    def test_saving_keeps_the_lines_that_were_not_touched(self):
        text = "a\n\tb\n    c\n\td\te\n\t"
        self.assertEqual(ask("save", text=text), "// new\n" + text)

    def test_change_tells_its_first_line(self):
        self.assertEqual(ask("edit", text="a\nb\nc"), [["a\nb\nc", 0], ["a\nxyb\nc", 1], ["a\nb\nc", 1], ["a\nxyb\nc", 1], ["a\nxyb\nxyb\nc", 1]])

    def test_symbols(self):
        self.assertEqual(ask("symbols", "a.py", text="class A:\n    def b(self):\n        pass"), ["A", "b(self)"])
        self.assertEqual(ask("symbols", "a.cpp", text="struct A {\nint b;\n};\nvoid Run(int a) {"), ["A", "Run(int a)"])
        self.assertEqual(ask("symbols", "a.go", text="func (a *B) Run() {"), ["Run"])


if __name__ == "__main__":
    unittest.main()
