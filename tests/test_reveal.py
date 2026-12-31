"""Checks that the tree of the Explorer goes to the file that the person looks at, also where it takes a scroll.
Run from this folder: python -m unittest test_reveal.py
"""
import unittest

from editor import FolderTest


class RevealTest(FolderTest):
    def test_file_far_down_in_closed_folders_is_shown(self):
        for number in range(80):
            self.write(f"deep/a{number:02}.txt", "x\n")
        self.write("deep/er/x.txt", "x\n")
        self.write("deep/zz.txt", "z\n")
        before, after = self.play("see side/deep", "names", "open deep/zz.txt", "wait 10", "see side/zz.txt", "names")

        def side(state):
            return [name for where, name, _, _ in state["names"] if where == "side"]

        # The rows that are out of sight have no name, so zz.txt is there only when the tree opened and scrolled to it.
        self.assertNotIn("zz.txt", side(before))
        self.assertIn("zz.txt", side(after))
        self.assertNotIn("a00.txt", side(after), "the tree did not scroll: this folder is too short to tell")


if __name__ == "__main__":
    unittest.main()
