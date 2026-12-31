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
SOURCES = ["tests/code_probe.cpp", "src/code/blocks.cpp", "src/code/text_buffer.cpp", "src/code/text_find.cpp", "src/ui/find_text.cpp", "src/code/syntax.cpp", "src/code/languages.cpp", "src/settings/settings.cpp",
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


def run(text, *steps):
    """What is there after each of the steps."""
    return ask("run", text=json.dumps({"text": text, "steps": steps}))


def after(text, *steps):
    """The text after the last step."""
    return run(text, *steps)[-1]["text"]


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

    def test_where_the_tabs_are(self):
        self.assertEqual(ask("tabs", text="\tone\ttwo\r\n    three\n  \tfour"), [[0, 7], [], [2], [0, 4]])
        self.assertEqual(ask("tabs", text="    one"), [[], []])

    def test_change_tells_its_first_line(self):
        self.assertEqual(ask("edit", text="a\nb\nc"), [["a\nb\nc", 0], ["a\nxyb\nc", 1], ["a\nb\nc", 1], ["a\nxyb\nc", 1], ["a\nxyb\nxyb\nc", 1]])

    def test_symbols(self):
        self.assertEqual(ask("symbols", "a.py", text="class A:\n    def b(self):\n        pass"), ["A", "b(self)"])
        self.assertEqual(ask("symbols", "a.cpp", text="struct A {\nint b;\n};\nvoid Run(int a) {"), ["A", "Run(int a)"])
        self.assertEqual(ask("symbols", "a.go", text="func (a *B) Run() {"), ["Run"])


class PairTest(unittest.TestCase):
    """What closes a bracket or a quote is put in by itself."""

    def closing(self, name, *places):
        return ask("closing", name, text=json.dumps({"at": places}))

    def test_what_is_after_the_cursor_decides(self):
        self.assertEqual(self.closing("a.py", *[["f", rest, "("] for rest in ("", " a", ")", "]", ",", ";", "a", "1", "\"", "(")]), [")"] * 6 + [""] * 4)
        self.assertEqual(self.closing("a.txt", ["", "", "["], ["", "", "{"], ["", "", "\""]), ["]", "}", ""])

    def test_quotes_need_a_place_for_a_text(self):
        self.assertEqual(self.closing("a.py", ["a = ", "", "'"], ["# ", "", "'"], ["a = 'b ", "", '"'], ['"""\n', "", "'"], ["# ", "", "("], ["don", "", "'"], ["f", "", "'"], ["'\\", "", "'"]),
                         ["'", "", "", "", ")", "", "'", ""])
        self.assertEqual(self.closing("a.cpp", ["/*\n", "", '"'], ["/*\n*/ ", "", '"'], ["1", "", "'"], ["", "", "`"]), ["", '"', "", ""])
        self.assertEqual(self.closing("a.ts", ["a = ", "", "`"]) + self.closing("a.rs", ["a: &", "", "'"]) + self.closing("a.md", ["", "", "'"]), ["`", "", ""])
        self.assertEqual(self.closing("a.html", ["<script>\na = ", "", "`"], ["<a b=", ">", '"'], ["", "", "`"]), ["`", '"', ""])

    def test_three_quotes_are_closed_by_three(self):
        self.assertEqual(self.closing("a.py", ['""', "", '"'], ['"', "", '"'], ['a = """b""', "", '"']) + self.closing("a.js", ['""', "", '"']), ['"""', "", "", ""])
        steps = run("", ["type", '""'], ["pair", '"', '"""'], ["erase", False, False], ["undo"], ["redo"])
        self.assertEqual([step["text"] for step in steps], ['""', '"' * 6, '"' * 4, '"' * 6, '"' * 4])
        self.assertEqual(run("", ["type", '""'], ["pair", '"', '"""'], ["type", "a"], *[["over", '"']] * 4)[-1], run('"""a"""', ["select", 0, 7, 0, 7])[-1])

    def test_closing_sign_goes_over_the_one_that_was_put_in(self):
        steps = run(" x", ["pair", "(", ")"], ["type", "a"], ["pair", "[", "]"], ["over", ")"], ["over", "]"], ["over", ")"], ["over", ")"])
        self.assertEqual([(step["text"], step["selection"][3]) for step in steps], [("() x", 1), ("(a) x", 2), ("(a[]) x", 3), ("(a[]) x", 3), ("(a[]) x", 4), ("(a[]) x", 5), ("(a[]) x", 5)])

    def test_only_while_the_cursor_stays_between_them(self):
        away = ["pair", "(", ")"], ["go by", CursorTest.LEFT, False], ["go by", CursorTest.RIGHT, False]
        self.assertEqual(run("", *away, ["over", ")"])[-1]["selection"], [0, 1, 0, 1])
        self.assertEqual(run("", *away, ["erase", False, False])[-1]["text"], ")")
        self.assertEqual(run("()", ["select", 0, 1, 0, 1], ["erase", False, False])[-1]["text"], ")", "the person typed both")

    def test_backspace_between_the_two_takes_both(self):
        self.assertEqual(after("", ["pair", "(", ")"], ["pair", "[", "]"], ["erase", False, False]), "()")
        self.assertEqual(after("", ["pair", "(", ")"], ["type", "a"], ["erase", False, False], ["erase", False, False]), "")
        self.assertEqual(after("", ["pair", "(", ")"], ["type", "a"], ["erase", False, False], ["erase", True, False]), "(")

    def test_selection_is_surrounded_and_stays(self):
        steps = run("one\ntwo", ["select", 0, 1, 1, 1], ["around", "(", ")"], ["undo"], ["select", 0, 3, 0, 1], ["around", '"', '"'])
        self.assertEqual([(step["text"], step["selection"]) for step in steps[1:]],
                         [("o(ne\nt)wo", [0, 2, 1, 1]), ("one\ntwo", [0, 1, 1, 1]), ("one\ntwo", [0, 3, 0, 1]), ('o"ne"\ntwo', [0, 4, 0, 2])])


class GuideTest(unittest.TestCase):
    """The lines that show the steps of the indent."""

    def guides(self, *lines):
        return [list(each) for each in zip(*ask("guides", text="\n".join(lines)), strict=True)]

    def test_each_step_has_one_and_empty_lines_go_on(self):
        self.assertEqual(self.guides("a", "    b", "", "        c", "", "    d", "", "e", "  f", "")[0], [0, 1, 2, 2, 2, 1, 1, 0, 1, 0])

    def test_the_one_of_the_block_of_each_line(self):
        inside, inner, none = [0, 1, 5], [1, 2, 3], [-1, 0, -1]
        self.assertEqual(self.guides("if a {", "    if b {", "        c", "", "    }", "    d", "}", "e")[1], [inside, inner, inner, inner, inner, inside, inside, none])


class FoldTest(unittest.TestCase):
    """What can be closed, and which lines are left to see."""

    CODE = "int F() {\n    if (a) {\n        b;\n        c;\n    } else {\n        d;\n        e;\n    }\n}\n\nint g;"

    def folds(self, name, *lines):
        return ask("folds", name, text=json.dumps({"text": "\n".join(lines), "steps": []}))[0]

    def seen(self, *steps, text=CODE, name="a.cpp"):
        return ask("folds", name, text=json.dumps({"text": text, "steps": steps}))[1:]

    def test_between_brackets(self):
        self.assertEqual(self.folds("a.cpp", *self.CODE.split("\n")), [[0, 7], [1, 3], [4, 6]])
        self.assertEqual(self.folds("a.js", "call({", "    a: [", "        1,", "    ],", "}, b", ");"), [[0, 4], [1, 2]], "the longest one of a line")
        self.assertEqual(self.folds("a.cpp", "f() {", "}", "g()", "{", "    a", "}"), [[3, 4]], "nothing to hide in the first one")

    def test_brackets_that_are_text_or_wrong_do_not_count(self):
        self.assertEqual(self.folds("a.cpp", "{", '    "}";', "    // }", "    /* }", "    } */", "    a )", "}"), [[0, 5]])
        self.assertEqual(self.folds("a.cpp", "{", "    ( [", "    a", "}", "{", "    b"), [[0, 2]])

    def test_by_the_indent(self):
        self.assertEqual(self.folds("a.py", "class A:", "    def b(self):", "        c = {", "        }", "", "    def d(self):", "        pass", "", "", "e = 1"), [[0, 6], [1, 3], [5, 6]])
        self.assertEqual(self.folds("a.yaml", "", "a:", "  b:", "    - c", "  d: 1", ""), [[1, 4], [2, 3]])

    def test_a_closed_one_leaves_its_first_line(self):
        self.assertEqual(self.seen(["close", 1], ["close", 4], ["close", 0], ["open", 0], ["open-all"], ["close-all"], ["show", 5]),
                         [[0, 1, 4, 5, 6, 7, 8, 9, 10], [0, 1, 4, 7, 8, 9, 10], [0, 8, 9, 10], [0, 1, 4, 7, 8, 9, 10], list(range(11)), [0, 8, 9, 10], [0, 1, 4, 5, 6, 7, 8, 9, 10]])

    def test_the_smallest_one_around_a_line(self):
        answers = self.seen(["around", 2], ["close", 1], ["around", 1], ["around", 5], ["around", 9])
        self.assertEqual([answers[0], *answers[2:]], [[[1, 3], None], [[0, 7], [1, 3]], [[4, 6], None], [None, None]])

    def test_a_change_moves_what_is_closed(self):
        closed = [0, 1, 4, 5, 6, 7, 8, 9, 10]
        for way in ("replace", "type"):
            with self.subTest(way):
                self.assertEqual(self.seen(["close", 1], [way, [0, 0], [0, 0], "// 1\n// 2\n"])[1], [0, 1, 2, 3, 6, 7, 8, 9, 10, 11, 12], "lines above it")
                self.assertEqual(self.seen(["close", 1], [way, [9, 0], [9, 0], "x\n\n"])[1], [*closed, 11, 12], "lines below it")
                self.assertEqual(self.seen(["close", 1], [way, [1, 8], [1, 9], "abc"])[1], closed, "its first line")
                self.assertEqual(self.seen(["close", 1], [way, [2, 0], [2, 0], "x;\n"])[1], [0, 1, 5, 6, 7, 8, 9, 10, 11], "lines inside of it")

    def test_a_line_before_the_first_one_leaves_it_closed(self):
        self.assertEqual(self.seen(["close", 1], ["replace", [1, 0], [1, 0], "\n"])[1], [0, 1, 2, 5, 6, 7, 8, 9, 10, 11])

    def test_one_that_is_gone_shows_its_lines(self):
        self.assertEqual(self.seen(["close", 1], ["replace", [1, 0], [4, 5], "x;"])[1], list(range(8)))
        self.assertEqual(self.seen(["close", 1], ["type", [1, 0], [4, 5], "x;"])[1][:2], [0, 1])

    def test_the_first_lines_that_stay_at_the_top(self):
        def leads(top, *before, most=5):
            return self.seen(*before, ["leads", top, most])[-1]

        self.assertEqual([leads(top) for top in (0, 0.5, 1, 1.5, 2)], [[], *[[[0, 0], [1, 1]]] * 4])
        self.assertEqual([leads(top) for top in (2.5, 3, 3.5)], [[[0, 0], [1, 0.5]], [[0, 0]], [[0, 0], [4, 1]]], "the end of a block pushes it out")
        self.assertEqual([leads(top) for top in (6.75, 7.5, 8)], [[[0, 0]], [[0, -0.5]], []])
        self.assertEqual(leads(2, most=1), [[0, 0]])
        self.assertEqual(leads(1.5, ["close", 1]), [[0, 0], [4, 1]], "a closed one has nothing below")
        self.assertEqual(leads(0.5, ["close-all"]), [])

    def wrapped(self, columns, *steps, text):
        """The letters of each row after each step, "~" before the ones that go on with the line of the row above."""
        answers = self.seen(["wrap", columns], *steps, text=text)
        return [[letters if at == 0 or answer[at - 1][0] != line else "~" + letters for at, (line, letters) in enumerate(answer)] for answer in answers]

    def test_long_lines_break_at_words_and_signs(self):
        for text, rows in {
            "": [""],
            "0123456789": ["0123456789"],
            "one two three four": ["one two ", "~three four"],
            "one two th four": ["one two th ", "~four"],
            "one two th  four": ["one two ", "~th  four"],
            "a.b(c, d).ef[g]": ["a.b(c, d).", "~ef[g]"],
            "abc sum(one, two)": ["abc sum", "~(one, two)"],
            "0123456789abcdefghijkl": ["0123456789", "~abcdefghij", "~kl"],
            "ab 0123456789abc": ["ab ", "~0123456789", "~abc"],
        }.items():
            with self.subTest(text):
                self.assertEqual(self.wrapped(10, text=text), [rows])

    def test_the_rows_of_an_indented_line_have_less_room(self):
        self.assertEqual(self.wrapped(12, text="    one two three x"), [["    one two ", "~three x"]])
        self.assertEqual(self.wrapped(10, text=" " * 8 + "one two three"), [[" " * 8 + "on", "~e two ", "~three"]], "at most half of it is left empty")
        self.assertEqual(self.wrapped(10, text=" " * 12 + "one"), [[" " * 10, "~  one"]])

    def test_letters_of_more_bytes_are_never_cut(self):
        self.assertEqual(self.wrapped(10, text="ação não é"), [["ação não é"]])
        self.assertEqual(self.wrapped(5, text="😀" * 5), [["😀😀", "~😀😀", "~😀"]])
        self.assertEqual(self.wrapped(1, text="😀é"), [["😀", "~é"]], "a letter that has no room goes over the end")
        self.assertEqual(self.wrapped(7, text="abc 👨\u200d👩 x"), [["abc ", "~👨\u200d👩 x"]])

    def test_wrapped_lines_follow_changes_and_folds(self):
        text = "a b c {\n    d e f\n}\nx"
        self.assertEqual(self.wrapped(4, ["close", 0], ["open", 0], ["type", [2, 0], [2, 1], "1 2 3\n4 5 6"], ["type", [0, 0], [3, 0], ""], ["wrap", 20], text=text),
                         [["a b ", "~c {", "    ", "~d ", "~e ", "~f", "}", "x"], ["a b ", "~c {", "}", "x"], ["a b ", "~c {", "    ", "~d ", "~e ", "~f", "}", "x"],
                             ["a b ", "~c {", "    ", "~d ", "~e ", "~f", "1 2 ", "~3", "4 5 ", "~6", "x"], ["4 5 ", "~6", "x"], ["4 5 6", "x"]])
        self.assertEqual(self.seen(["wrap", 4], ["unwrap"], text=text)[1], [0, 1, 2, 3])

    def test_the_first_lines_at_the_top_count_rows(self):
        self.assertEqual(self.seen(["wrap", 4], ["leads", 1, 5], ["leads", 5.5, 5], text="a b c {\n    d e f\n}\nx")[1:], [[[0, 0]], [[0, -0.5]]])

    def test_wrap_of_a_long_text_costs_little(self):
        took = ask("wrap pace", text="")
        print("\nwrap, ms: 100 thousand short lines {:.1f}, one of them {:.2f}; long ones {:.1f}, one {:.2f}; 1 million letters of words {:.1f}, of one word {:.1f}, of emoji {:.1f}".format(*took))
        self.assertLess(took[1], 5)

    def test_a_long_block_costs_little(self):
        guide, find, take, rows, leads, follow = ask("pace", text="")
        print(f"\n120 thousand lines: guide {guide:.2f} ms, folds {find:.1f}, take {take:.2f}, 100 rows {rows:.4f}, follow {follow:.3f}")
        self.assertLess(guide, 2)
        self.assertLess(rows, 1)


class CursorTest(unittest.TestCase):
    """Where the cursor goes, what is selected, and what one key adds or takes away."""
    LEFT, RIGHT, UP, DOWN, WORD_LEFT, WORD_RIGHT, LINE_START, LINE_END, PAGE_UP, PAGE_DOWN, START, END = range(12)

    def places(self, text, *steps):
        return [step["selection"][2:] for step in run(text, *steps)]

    def go(self, text, start, *movements):
        return self.places(text, ["select", *start, *start], *[["go by", each, False] for each in movements])[1:]

    def test_every_movement(self):
        text = "  one two\n\u00e9\nlast line"
        self.assertEqual(self.go(text, (0, 9), self.RIGHT, self.RIGHT, self.RIGHT, self.LEFT, self.LEFT, self.LEFT), [[1, 0], [1, 2], [2, 0], [1, 2], [1, 0], [0, 9]])
        self.assertEqual(self.go(text, (0, 2), self.WORD_RIGHT, self.WORD_RIGHT, self.WORD_LEFT, self.WORD_LEFT), [[0, 6], [0, 9], [0, 6], [0, 2]])
        self.assertEqual(self.go(text, (0, 7), self.DOWN, self.DOWN, self.UP, self.UP), [[1, 2], [2, 7], [1, 2], [0, 7]], "a short line does not take the column away")
        self.assertEqual(self.go(text, (0, 5), self.LINE_START, self.LINE_START, self.LINE_START, self.LINE_END), [[0, 2], [0, 0], [0, 2], [0, 9]])
        self.assertEqual(self.go(text, (0, 1), self.PAGE_DOWN, self.PAGE_UP, self.END, self.START), [[2, 1], [0, 1], [2, 9], [0, 0]])

    def test_selection_grows_with_the_cursor_and_ends_at_its_side(self):
        steps = run("one two", ["select", 0, 4, 0, 4], ["go by", self.RIGHT, True], ["go by", self.LINE_END, True], ["go by", self.LEFT, False])
        self.assertEqual([step["selection"] for step in steps], [[0, 4, 0, 4], [0, 4, 0, 5], [0, 4, 0, 7], [0, 4, 0, 4]])

    def test_all_a_word_and_a_line(self):
        steps = run("one two_3!\nend", ["all"], ["word", 0, 6], ["line", 0], ["line", 1])
        self.assertEqual([step["selection"] for step in steps], [[0, 0, 1, 3], [0, 4, 0, 9], [0, 0, 1, 0], [1, 0, 1, 3]])

    def test_bracket_that_pairs(self):
        text = "a(b[1]\n(c))"
        self.assertEqual(self.places(text, ["select", 0, 1, 0, 1], ["bracket"], ["bracket"], ["select", 0, 4, 0, 4], ["bracket"], ["select", 0, 0, 0, 0], ["bracket"])[1:],
                         [[1, 3], [0, 1], [0, 4], [0, 5], [0, 0], [0, 0]])
        far = "(" + "." * 100 + "\n)"
        self.assertEqual(self.places(far, ["bracket", 101], ["bracket", 102]), [[0, 0], [1, 0]], "the pair is looked for only in as many letters")

    def test_new_line_keeps_the_indent_and_goes_deeper_after_an_opening(self):
        self.assertEqual(after("  a", ["select", 0, 3, 0, 3], ["new line"]), "  a\n  ")
        self.assertEqual(after("  a {", ["select", 0, 5, 0, 5], ["new line"], ["type", "b"]), "  a {\n      b")

    def test_new_line_between_two_brackets_puts_the_second_in_its_own_line(self):
        steps = run("  a {}", ["select", 0, 5, 0, 5], ["new line"], ["undo"])
        self.assertEqual((steps[1]["text"], steps[1]["selection"][2:], steps[2]["text"]), ("  a {\n      \n  }", [1, 6], "  a {}"))
        self.assertEqual(after("(]", ["select", 0, 1, 0, 1], ["new line"]), "(\n    ]")

    def test_erase(self):
        start = ["select", 0, 4, 0, 4]
        self.assertEqual([after("one two", start, ["erase", forward, word]) for forward, word in ((False, False), (True, False), (False, True), (True, True))],
                         ["onetwo", "one wo", "two", "one "])
        self.assertEqual(after("one two", ["select", 0, 1, 0, 6], ["erase", True, True]), "oo", "a selection is all that goes")
        self.assertEqual(after("      a", ["select", 0, 6, 0, 6], ["erase", False, False]), "    a", "back to the indent")

    def test_indent_less(self):
        self.assertEqual(after("      a\n  b\nc", ["all"], ["indent", True]), "  a\nb\nc")

    def test_many_changes_are_one_step(self):
        steps = run("one two\nthree", ["select", 0, 7, 0, 7], ["replace many", [[1, 0, 1, 5, "3"], [0, 0, 0, 3, "a\nb"], [0, 0, 0, 0, "# "]]], ["undo"], ["redo"], ["replace many", [[0, 0, 0, 3, "x"], [0, 2, 0, 3, "y"]]])
        self.assertEqual([step["text"] for step in steps[1:]], ["# a\nb two\n3", "one two\nthree", "# a\nb two\n3", "# a\nb two\n3"])
        self.assertEqual(steps[1]["selection"], [1, 5, 1, 5])

    def test_redo(self):
        self.assertEqual(after("a", ["type", "b"], ["undo"], ["redo"]), "ba")


class CaretTest(unittest.TestCase):
    """Several cursors at once. A place is [line, column of the anchor, line, column of the cursor]."""
    @staticmethod
    def at(*places):
        return ["carets", *[[*place, *place] for place in places]]

    def shows(self, text, *steps):
        last = run(text, *steps)[-1]
        return last["text"], last["carets"]

    def test_typing_and_undo_are_one_step(self):
        start = self.at((0, 1), (0, 2), (2, 0))
        states = run("abc\n\nd", start, ["type", "x"], ["type", "yz"], ["undo"], ["redo"])
        self.assertEqual([state["text"] for state in states[1:]], ["axbxc\n\nxd", "axyzbxyzc\n\nxyzd", "abc\n\nd", "axyzbxyzc\n\nxyzd"])
        self.assertEqual(states[3]["carets"], states[0]["carets"])
        self.assertEqual(states[4]["carets"], [[0, 4, 0, 4], [0, 8, 0, 8], [2, 3, 2, 3]])

    def test_lines_that_come_and_go_move_the_ones_below(self):
        self.assertEqual(self.shows("ab\ncd", self.at((0, 1), (1, 1)), ["type", "1\n2"]), ("a1\n2b\nc1\n2d", [[1, 1, 1, 1], [3, 1, 3, 1]]))
        self.assertEqual(self.shows("ab\ncd\nef", self.at((1, 0), (2, 0)), ["erase", False, False]), ("abcdef", [[0, 2, 0, 2], [0, 4, 0, 4]]))
        self.assertEqual(self.shows("  a\n  b", self.at((0, 3), (1, 3)), ["new line"], ["type", "x"])[0], "  a\n  x\n  b\n  x")

    def test_what_one_takes_away_is_gone_for_the_other(self):
        self.assertEqual(self.shows("one two", self.at((0, 1), (0, 2)), ["erase", True, True]), ("otwo", [[0, 1, 0, 1]]))
        self.assertEqual(self.shows("ab   cd", self.at((0, 3), (0, 5)), ["erase", False, True]), ("cd", [[0, 0, 0, 0]]))

    def test_ones_that_meet_become_one(self):
        self.assertEqual(run("abc", self.at((0, 1), (0, 0), (0, 1)))[0]["carets"], [[0, 1, 0, 1], [0, 0, 0, 0]])
        self.assertEqual(run("abcd", ["carets", [0, 0, 0, 2], [0, 2, 0, 4], [0, 1, 0, 1]])[0]["carets"], [[0, 0, 0, 2], [0, 2, 0, 4]])
        self.assertEqual(run("abcd", ["carets", [0, 3, 0, 1], [0, 2, 0, 4]])[0]["carets"], [[0, 4, 0, 1]])

    def test_a_click_adds_one_and_takes_it_away(self):
        states = run("abc", ["toggle", 0, 2], ["toggle", 0, 3], ["toggle", 0, 0], ["toggle", 0, 2])
        self.assertEqual([len(state["carets"]) for state in states], [2, 3, 2, 1])

    def test_pairs(self):
        typed = self.at((0, 0), (1, 0)), ["pair", "(", ")"], ["type", "x"]
        self.assertEqual(self.shows("\n", *typed, ["over", ")"], ["type", ";"])[0], "(x);\n(x);")
        self.assertEqual(self.shows("\n", *typed[:2], ["erase", False, False])[0], "\n")
        self.assertEqual(self.shows("a b", ["carets", [0, 0, 0, 1], [0, 2, 0, 3]], ["around", "[", "]"]), ("[a] [b]", [[0, 1, 0, 2], [0, 5, 0, 6]]))

    def test_next_same_word(self):
        states = run("on one on\non", ["select", 0, 1, 0, 1], *[["select next"]] * 4)
        self.assertEqual([state["carets"] for state in states[1:]], [[[0, 0, 0, 2]], [[0, 0, 0, 2], [0, 7, 0, 9]], [[0, 0, 0, 2], [0, 7, 0, 9], [1, 0, 1, 2]], [[0, 0, 0, 2], [0, 7, 0, 9], [1, 0, 1, 2]]])
        self.assertEqual(self.shows("on one On", ["select", 0, 0, 0, 2], ["select next"])[1], [[0, 0, 0, 2], [0, 3, 0, 5]])

    def test_capital_letters_of_the_same_text(self):
        """After a word they count, and after a selection only when Find is told so."""
        text, chosen = "on On on", ["select", 0, 0, 0, 2]
        self.assertEqual(self.shows(text, ["select", 0, 0, 0, 0], ["select next"], ["select next"])[1], [[0, 0, 0, 2], [0, 6, 0, 8]])
        self.assertEqual(self.shows(text, chosen, ["select next"], ["select next"])[1], [[0, 0, 0, 2], [0, 3, 0, 5], [0, 6, 0, 8]])
        self.assertEqual(self.shows(text, chosen, ["select next", "case"])[1], [[0, 0, 0, 2], [0, 6, 0, 8]])
        self.assertEqual(self.shows(text, chosen, ["select same"], ["type", "x"])[0], "x x x")
        self.assertEqual(self.shows(text, chosen, ["select same", "case"], ["type", "x"])[0], "x On x")
        self.assertEqual(self.shows(text, ["select", 0, 0, 0, 0], ["select same"], ["type", "x"])[0], "x On x")
        self.assertEqual(self.shows("a\nb\nA\nB", ["select", 0, 0, 1, 1], ["select same"], ["type", "x"])[0], "x\nx")

    def test_all_the_same(self):
        self.assertEqual(self.shows("on one on\non", ["select", 0, 8, 0, 8], ["select same"], ["type", "x"])[0], "x one x\nx")
        self.assertEqual(self.shows("a\nb\na\nb", ["select", 0, 0, 1, 1], ["select same"], ["type", "x"])[0], "x\nx")

    def test_copy_cut_and_paste(self):
        chosen = ["carets", [1, 0, 1, 1], [0, 0, 0, 1]]
        self.assertEqual(run("ab\ncd", chosen)[0]["copied"], "a\nc")
        self.assertEqual(self.shows("ab\ncd", chosen, ["paste", "1\n2\n"])[0], "1b\n2d")
        self.assertEqual(self.shows("ab\ncd", chosen, ["paste", "1"])[0], "1b\n1d")
        states = run("a\nb\nc", self.at((0, 0), (0, 1), (1, 0)), ["cut"], ["undo"])
        self.assertEqual((states[0]["copied"], states[1]["text"], states[2]["text"]), ("a\nb\n", "c", "a\nb\nc"))

    def test_line_commands(self):
        two = self.at((0, 1), (0, 0), (1, 1))
        for step, wanted in ((["comment"], "// a\n// b\nc"), (["indent", False], "    a\n    b\nc"), (["copy", 1], "a\na\nb\nb\nc"), (["move", 1], "c\na\nb"), (["join"], "a b\nc"), (["sort", True], "b\na\nc")):
            states = run("a\nb\nc", two, step, ["undo"])
            self.assertEqual((states[1]["text"], states[2]["text"]), (wanted, "a\nb\nc"), step)
        self.assertEqual(self.shows("a\nb\nc", two, ["comment"])[1], [[0, 4, 0, 4], [0, 3, 0, 3], [1, 4, 1, 4]])

    def test_moves(self):
        self.assertEqual(self.shows("abcd\n\nabcd", self.at((0, 3), (0, 1)), ["go by", 3, False], ["go by", 3, False])[1], [[2, 3, 2, 3]])


class LineTest(unittest.TestCase):
    """The commands that work on the lines of the selection."""

    def test_copy_keeps_the_selection_on_the_copy(self):
        down = run("a\nb\nc", ["select", 0, 0, 1, 1], ["copy", 1], ["copy", 1], ["undo"], ["undo"])
        self.assertEqual([step["text"] for step in down[1:]], ["a\nb\na\nb\nc", "a\nb\na\nb\na\nb\nc", "a\nb\na\nb\nc", "a\nb\nc"])
        self.assertEqual(down[1]["selection"], [2, 0, 3, 1])
        up = run("a\nb\nc", ["select", 0, 0, 1, 1], ["copy", -1])[-1]
        self.assertEqual((up["text"], up["selection"]), ("a\nb\na\nb\nc", [0, 0, 1, 1]))

    def test_move(self):
        steps = run("a\nb\nc", ["select", 2, 1, 2, 1], ["move", -1], ["move", -1], ["move", -1], ["move", 1], ["undo"])
        self.assertEqual([step["text"] for step in steps[1:]], ["a\nc\nb", "c\na\nb", "c\na\nb", "a\nc\nb", "c\na\nb"])
        self.assertEqual(steps[2]["selection"], [0, 1, 0, 1])

    def test_line_where_the_selection_only_ends_does_not_count(self):
        whole = ["select", 0, 0, 1, 0]
        self.assertEqual(after("a\nb\nc", whole, ["move", 1]), "b\na\nc")
        self.assertEqual(after("a\nb\nc", whole, ["copy", 1]), "a\na\nb\nc")
        self.assertEqual(after("a\nb\nc", whole, ["comment"]), "// a\nb\nc")
        self.assertEqual(after("a\nb\nc", whole, ["indent", False]), "    a\nb\nc")

    def test_comment_and_back(self):
        steps = run("  a\n\n    b", ["select", 0, 0, 2, 1], ["comment"], ["comment"])
        self.assertEqual([step["text"] for step in steps[1:]], ["  // a\n\n  //   b", "  a\n\n    b"])

    def test_join(self):
        self.assertEqual(after("a  \n   b\n\n  c\nd", ["select", 0, 0, 3, 1], ["join"]), "a b c\nd")
        steps = run("ab\n    c\nd", ["select", 0, 0, 0, 0], ["join"], ["join"], ["join"], ["undo"], ["undo"])
        self.assertEqual([step["text"] for step in steps[1:]], ["ab c\nd", "ab c d", "ab c d", "ab c\nd", "ab\n    c\nd"])
        self.assertEqual(steps[1]["selection"], [0, 2, 0, 2])

    def test_sort(self):
        text = "b\nA\n\u00e1z\nB\na\n"
        steps = run(text, ["sort", False], ["sort", True], ["undo"], ["undo"])
        self.assertEqual([step["text"] for step in steps], ["a\nA\n\u00e1z\nb\nB\n", "B\nb\n\u00e1z\nA\na\n", "a\nA\n\u00e1z\nb\nB\n", text])
        self.assertEqual(after("d\nc\nb\na", ["select", 1, 0, 3, 0], ["sort", False]), "d\nb\nc\na")


class FindInTextTest(unittest.TestCase):
    TEXT = "Cat cat\nconcat cat_1\ncat"

    def found(self, *asked, text=TEXT):
        return [place[:2] for place in run(text, ["find", *asked])[-1]["matches"]]

    def test_each_option(self):
        self.assertEqual(self.found("cat", False, False, False), [[0, 0], [0, 4], [1, 3], [1, 7], [2, 0]])
        self.assertEqual(self.found("cat", True, False, False), [[0, 4], [1, 3], [1, 7], [2, 0]])
        self.assertEqual(self.found("cat", False, True, False), [[0, 0], [0, 4], [2, 0]])
        self.assertEqual(self.found("cat", True, True, False), [[0, 4], [2, 0]])
        self.assertEqual(self.found("^c.t", False, False, True), [[0, 0], [2, 0]])
        self.assertEqual(self.found("c.t", False, False, False), [])

    def test_wrong_and_slow_expressions_say_so(self):
        wrong, right = run(self.TEXT, ["find", "(", False, False, True], ["find", "(ca)", False, False, True])
        self.assertEqual((wrong["matches"], wrong["problem"]), ([], "This is not a valid regular expression"))
        self.assertEqual((len(right["matches"]), right["problem"]), (5, ""))
        slow = run("a" * 40 + "!", ["find", "(a+)+$", False, False, True])[-1]
        self.assertEqual((slow["matches"], slow["problem"]), ([], "This regular expression takes too long"))

    def test_steps_go_around(self):
        steps = run(self.TEXT, ["select", 0, 5, 0, 5], ["find", "cat", True, False, False], ["go", 0], ["go", 1], ["go", 1], ["go", 1], ["go", -1])
        self.assertEqual([step["selected"] for step in steps], [0, 0, 2, 3, 4, 1, 4])

    def test_in_selection(self):
        steps = run(self.TEXT, ["find", "cat", False, False, False], ["select", 0, 3, 1, 6], ["in selection", True], ["select", 0, 0, 0, 0], ["type", "cat\n"],
                    ["replace all", "dog"], ["in selection", False])
        self.assertEqual([place[:2] for place in steps[2]["matches"]], [[0, 4], [1, 3]])
        self.assertEqual([place[:2] for place in steps[4]["matches"]], [[1, 4], [2, 3]], "the part goes with its text")
        self.assertEqual(steps[5]["text"], "cat\nCat dog\ncondog cat_1\ncat")
        self.assertEqual(len(steps[6]["matches"]), 4)

    def test_replace(self):
        steps = run(self.TEXT, ["find", "(c)(at)", True, False, True], ["go", 0], ["replace", "$2$1"], ["replace all", "<$&>"], ["undo"], ["undo"])
        self.assertEqual([step["text"] for step in steps[2:]], ["Cat atc\nconcat cat_1\ncat", "Cat atc\ncon<cat> <cat>_1\n<cat>", "Cat atc\nconcat cat_1\ncat", self.TEXT])
        self.assertEqual(after("a.b", ["find", ".", False, False, False], ["replace all", "$&"]), "a$&b")

    def test_matches_follow_every_change(self):
        self.assertEqual(ask("rounds", text=""), 0)


if __name__ == "__main__":
    unittest.main()
