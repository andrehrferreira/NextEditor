## 1. Implementation
- [ ] 1.1 screenshot shown to the operator — open: no proof found that the operator saw one; docs/images/hero.jpg can be shown (was 1.11 of phase1_workbench-base)
- [ ] 1.2 Search and replace in files with .gitignore, case, word and regular expression — open: search is there (test_workbench.SearchTest); missing replace in files, and a test of .gitignore (was 1.4 of phase3_explorer-and-search)
- [ ] 1.3 Tests for each operation — open: missing for reveal and replace (was 1.5 of phase3_explorer-and-search)
- [ ] 1.4 Split right and down, move a tab between groups by drag and by command — open: split and drag are there (test_workbench.GroupTest); missing a command that moves a tab to a group that exists (was 1.1 of phase5_editor-groups)
- [x] 1.5 Find why test_messages.UzEditorTest, test_reports.HangTest and test_update.ReturnTest passed only the second time, alone, in the push of 2026-12-28 (zig-out/unstable-tests.txt) — proof: three faults, each corrected: the list of pipes was read in parts and no pipe had the name for a moment after a request (test_messages.PipeTest, UzEditorTest); the report read the recorder before the line of the hang (test_reports.HangTest.test_what_the_recorder_gets_while_the_report_is_written_is_in_it); a window that Windows still took down counted as open (test_update.ReturnTest.test_a_window_that_windows_still_takes_down_comes_back). Not known: which of the two faults of the pipe the push met, and what held the folder in test_a_folder_that_is_gone_is_forgotten

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
