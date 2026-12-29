## 1. Implementation
- [ ] 1.1 Tree that follows changes on disk and stays fast with large folders — open: it follows the disk (test_tree_follows_the_disk); missing a proof with a large folder
- [ ] 1.2 New, rename, delete to the recycle bin, copy, move, reveal in Windows Explorer — open: new, rename, delete and reveal are there; missing copy and move
- [x] 1.3 Quick open (Ctrl+P) with fuzzy match (test_workbench.PaletteTest: test_file_is_found_by_some_of_its_letters)
- [ ] 1.4 Search and replace in files with .gitignore, case, word and regular expression — open: search is there (SearchTest); missing replace in files, and a test of .gitignore
- [ ] 1.5 Tests for each operation — open: missing for copy, move, reveal and replace

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
