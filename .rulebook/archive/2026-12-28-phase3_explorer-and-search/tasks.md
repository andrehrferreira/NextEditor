## 1. Implementation
- [x] 1.1 Tree that follows changes on disk and stays fast with large folders (test_tree_follows_the_disk, test_large_folder_goes_to_its_last_file)
- [x] 1.2 New, rename, delete to the recycle bin, copy, move, reveal in Windows Explorer (ExplorerTest, ExplorerFilesTest; reveal has no test, see 1.5)
- [x] 1.3 Quick open (Ctrl+P) with fuzzy match (test_workbench.PaletteTest: test_file_is_found_by_some_of_its_letters)
- 1.4 moved word for word to phase3_workbench-leftovers as 1.2, on 2026-12-28: Search and replace in files with .gitignore, case, word and regular expression
- 1.5 moved word for word to phase3_workbench-leftovers as 1.3, on 2026-12-28: Tests for each operation

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/explorer-and-search.md; explorer-copy-cut-paste.md in .rulebook/changes, 5d581ca)
- [x] 2.2 Write tests covering the new behavior (test_workbench.ExplorerTest, ExplorerFilesTest, SearchTest and PaletteTest; what is missing went with 1.5)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
