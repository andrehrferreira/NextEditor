"""Checks the preview of Markdown: what it shows, what it follows, and that no text makes it slow.

Build first (zig build), then: python -m unittest test_preview.py
"""
import unittest

from editor import FolderTest
from test_agent import picture

PLACE, BESIDE = "run markdown.preview", "run markdown.preview-side"
LONG = "# Start\n\n" + "".join(f"## Part {number}\n\nText of part {number}.\n\n" for number in range(1, 101))
SLOWEST = 250  # milliseconds of the processor for one frame. A busy computer changes them little
LONGEST = 3000  # milliseconds until a frame is over, with what other programs take. More is a wait that no processor time shows


class PreviewTest(FolderTest):
    def show(self, text, *steps, name="page.md"):
        """The last state after the steps in the preview of this text."""
        self.write(name, text)
        return self.play(f"open {name}", PLACE, "wait 20", *steps, "state")[-1]

    def blocks(self, text, *steps):
        return self.show(text, *steps)["blocks"]


class OpenTest(PreviewTest):
    def test_keys_show_it_in_place_and_go_back(self):
        self.write("page.md", "# One\n")
        shown, back = self.play("open page.md", "wait 5", "key ctrl+shift+v", "wait 10", "state", "key ctrl+shift+v", "wait 10", "state")
        self.assertEqual((shown["document"], shown["layout"], shown["blocks"]), ("preview:page.md", "1", ["1 title1 One"]))
        self.assertEqual(back["document"], "page.md")

    def test_keys_show_it_beside_the_text_which_keeps_the_keyboard(self):
        self.write("page.md", "# One\n")
        state = self.play("open page.md", "wait 5", "key ctrl+k", "key v", "wait 10", "type new", "wait 5", "state")[0]
        self.assertEqual((state["layout"], state["groups"][-1], state["document"]), ("row[1,2]", ["preview:page.md"], "page.md"))
        self.assertEqual(state["lineText"], "new# One")

    def test_only_markdown_has_it(self):
        self.write("notes.txt", "# One\n")
        self.assertIn("not available", self.play_problem("open notes.txt", "wait 5", PLACE))

    def play_problem(self, *steps):
        with self.assertRaises(AssertionError) as problem:
            self.play(*steps)
        return str(problem.exception)

    def test_it_follows_the_typing_before_it_is_saved(self):
        self.write("page.md", "One\n")
        state = self.play("open page.md", BESIDE, "wait 5", "key ctrl+home", "type # ", "wait 10", 'click "Preview page.md"', "wait 10", "state")[0]
        self.assertEqual((state["blocks"], state["unsaved"]), (["1 title1 One"], ["page.md"]))
        self.assertEqual((self.folder / "page.md").read_text(), "One\n")

    def test_it_comes_back_in_the_same_place(self):
        self.write("page.md", LONG)
        before = self.play_remembering("open page.md", PLACE, "wait 10", "key pagedown", "key pagedown", "key pagedown", "wait 20", "state")[0]
        after = self.play_remembering("wait 20", "state")[0]
        self.assertGreater(before["firstLine"], 30)
        self.assertEqual(after["document"], "preview:page.md")
        self.assertAlmostEqual(after["firstLine"], before["firstLine"], delta=0.3)


class BlockTest(PreviewTest):
    def test_titles_lists_and_tables(self):
        self.assertEqual(self.blocks("# One\n\nTwo\n---\n\n- a\n- [x] done\n- [ ] open\n\n| a | b |\n|---|--:|\n| 1 | 2 |\n| 3 |\n"),
                         ["1 title1 One", "3 title2 Two", "6 item a", "7 item done", "8 item open", "10 table 3x2"])

    def test_code_has_the_colours_of_its_language(self):
        code, plain = self.blocks('```cpp\nint a = 1; // one\n```\n\n```\nplain words\n```\n')
        self.assertEqual(plain, "5 code  1 in 0 colours")
        self.assertRegex(code, r"^1 code cpp 1 in [3-9] colours$")

    def test_html_of_a_readme(self):
        text = '<p align="center">\n  <a href="#x"><b>Install</b></a> &middot; now\n</p>\n\n<details>\n<summary>More</summary>\n\nInside\n\n</details>\n'
        self.assertEqual(self.blocks(text), ["2 text Install \u00b7 now", "5 details More"])
        self.assertEqual(self.blocks(text, 'click "More"', "wait 10")[-1], "8 text Inside")

    def test_table_with_tags_has_its_pictures_side_by_side(self):
        (self.folder / "wave.png").write_bytes(picture(60, 40))
        cell = '<td align="center" width="50%"><img src="wave.png" alt="{0}"><br>Words of {0}</td>'
        self.write("page.md", f"<table>\n<tr>\n{cell.format('Left')}\n{cell.format('Right')}\n</tr>\n</table>\n\nEnd\n")
        state, names = self.play("open page.md", PLACE, "wait 30", "state", "names")
        self.assertEqual(state["blocks"], ["1 table 1x2", "8 text End"])
        places = {name: (x, y) for _, name, x, y in names["names"]}
        self.assertEqual(places["Left"][1], places["Right"][1])
        self.assertLess(places["Left"][0], places["Right"][0])

    def test_pictures_by_the_path_from_the_file_and_in_the_middle(self):
        (self.folder / "images").mkdir()
        (self.folder / "images/a wave.png").write_bytes(picture(60, 40))
        self.write("docs/page.md", '![Plain](../images/a%20wave.png)\n\n<p align="center"><img src="../images/a wave.png" alt="Centred"></p>\n\n![Gone](gone.png)\n')
        state, names = self.play("open docs/page.md", PLACE, "wait 30", "state", "names")
        places = {name: x for _, name, x, _ in names["names"]}
        self.assertEqual(state["pictures"], 2)
        self.assertGreater(places["Centred"], places["Plain"] + 200)


class LinkTest(PreviewTest):
    def test_link_to_a_title(self):
        state = self.show("[Down](#part-90)\n\n" + LONG, 'click "Down"', "wait 20")
        self.assertEqual((state["document"], state["link"]), ("preview:page.md", "#part-90"))
        self.assertAlmostEqual(state["firstLine"], 3 + 2 + 89 * 4, delta=1)

    def test_link_to_a_title_that_is_closed_opens_it(self):
        state = self.show("[Down](#hidden)\n\n<details><summary>More</summary>\n\n## Hidden\n\n</details>\n", 'click "Down"', "wait 20")
        self.assertIn("5 title2 Hidden", state["blocks"])

    def test_link_to_another_page_shows_that_one_at_its_title(self):
        self.write("docs/other.md", LONG)
        state = self.show("[There](docs/other.md#part-50)\n", 'click "There"', "wait 30")
        self.assertEqual(state["document"], "preview:docs/other.md")
        self.assertAlmostEqual(state["firstLine"], 3 + 49 * 4, delta=1)

    def test_link_to_code_opens_it_at_the_line(self):
        self.write("src/a.py", "one = 1\ntwo = 2\nthree = 3\n")
        state = self.show("[Code](src/a.py#L3)\n", 'click "Code"', "wait 10")
        self.assertEqual((state["document"], state["line"]), ("src/a.py", 3))

    def test_address_of_a_file_opens_it(self):
        self.write("src/a.py", "one = 1\ntwo = 2\nthree = 3\n")
        state = self.show(f"[Code]({(self.folder / 'src/a.py').as_uri()}#L3)\n", 'click "Code"', "wait 10")
        self.assertEqual((state["document"], state["line"]), ("src/a.py", 3))

    def test_link_to_nothing_is_said(self):
        self.assertIn("no title", self.show("[Down](#nowhere)\n", 'click "Down"', "wait 10")["log"])


class TogetherTest(PreviewTest):
    """The text on the left and its preview on the right, in a window of 1600 x 1000."""
    CODE, PREVIEW = "move 600 500", "move 1250 500"

    def beside(self, *steps):
        self.write("page.md", LONG)
        return self.play("open page.md", BESIDE, "wait 20", *steps)

    def test_preview_follows_the_text(self):
        state = self.beside(self.CODE, "wheel -20", "wait 20", "click \"Preview page.md\"", "wait 10", "state")[0]
        self.assertGreater(state["firstLine"], 20)

    def test_text_follows_the_preview(self):
        page, text = self.beside(self.PREVIEW, "wheel -50", "wait 20", 'click "Preview page.md"', "wait 10", "state", "click 600 110", "wait 10", "state")
        self.assertGreater(page["firstLine"], 50)
        self.assertAlmostEqual(text["line"], page["firstLine"], delta=4)  # the click is in one of the first lines in sight

    def test_text_goes_where_a_link_goes(self):
        state = self.play_link("click 600 110", "wait 10", "state")
        self.assertAlmostEqual(state["line"], 5 + 89 * 4, delta=4)

    def play_link(self, *steps):
        self.write("page.md", "[Down](#part-90)\n\n" + LONG)
        return self.play("open page.md", BESIDE, "wait 20", 'click "Down"', "wait 20", *steps)[0]

    def test_preview_opens_where_the_text_is(self):
        self.write("page.md", LONG)
        state = self.play("open page.md", "wait 5", self.CODE, "wheel -50", "wait 10", PLACE, "wait 20", "state")[0]
        self.assertGreater(state["firstLine"], 50)

    def test_double_click_in_code_and_tables_goes_to_the_very_line(self):
        text = "# One\n\n| a | b |\n|---|---|\n" + "".join(f"| row {number} | x |\n" for number in range(1, 6)) + "\n```\n" + "".join(f"code {number}\n" for number in range(20)) + "```\n"
        self.write("page.md", text)
        lines = []
        for y in (170, 240, 420, 560):
            state = self.play("open page.md", PLACE, "wait 20", f"double 600 {y}", "wait 20", "state")[0]
            lines.append(state["lineText"])
        self.assertEqual(lines, ["| a | b |", "| row 2 | x |", "code 3", "code 10"])

    def test_double_click_goes_to_the_line_of_the_text(self):
        state = self.beside('double "Text of part 3."', "wait 20", "state")[0]
        self.assertEqual((state["document"], state["lineText"]), ("page.md", "Text of part 3."))

    def test_double_click_in_place_shows_the_text(self):
        state = self.show(LONG, 'double "Text of part 3."', "wait 20")
        self.assertEqual((state["document"], state["lineText"]), ("page.md", "Text of part 3."))


class HeavyTest(PreviewTest):
    """Broken and very long texts, with the longest frame of each one. Texts over 64 KB are read outside of the window."""

    def assert_fast(self, texts, *steps):
        for name, text in texts.items():
            with self.subTest(name):
                state = self.show(text, 'until "count">=1', *steps, "wait 20")
                print(f"{name}: {state['slowestWork']} ms of the processor, {state['slowest']} ms in all, {state['count']} blocks")
                self.assertLess(state["slowestWork"], SLOWEST)
                self.assertLess(state["slowest"], LONGEST)

    def test_broken_texts(self):
        size = 60_000  # read inside of the window, where every moment counts
        self.assert_fast({
            "open brackets": "[" * size, "open links": "[a](" * (size // 4), "links in links": "[" * 9000 + "a" + "](b)" * 9000,
            "ticks": "`" * size, "ticks of all lengths": "".join("`" * number + "a" for number in range(340)), "stars": "*a " * (size // 3), "marks": "***a **b *c ~~d __e " * (size // 20),
            "quotes": ">" * size, "tags": "<div>" * (size // 5) + "End", "comments": "a <!-- " * (size // 7), "tables with tags": "<table>\n" * (size // 8), "closed inside": "<details>" * (size // 9),
            "tabs": "```\n" + "\t" * size, "table of many columns": "|a" * 10_000 + "|\n" + "|-" * 10_000 + "|\n" + "|\n" * 10_000, "one word": "a" * size, "deep list": "".join(" " * number + "- a\n" for number in range(300)),
            "bytes": "".join(chr(1 + number * 7919 % 0x2FF) for number in range(size // 2)).translate(dict.fromkeys(range(0x7F, 0xA0))),
        })

    def test_very_long_texts(self):
        self.assert_fast({
            "book": LONG * 300, "code": "```cpp\n" + "int number = 1; // of many\n" * 100_000 + "```\n", "table": "| a | b | c |\n|---|---|---|\n" + "| one | `two` | **three** |\n" * 20_000,
            "list": "- one of *many*\n" * 50_000, "one line": "word " * 100_000,
        }, "move 900 500", "wheel -50", "wait 10", "key end", "wait 10")


if __name__ == "__main__":
    unittest.main()
