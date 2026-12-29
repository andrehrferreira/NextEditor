## 1. Implementation
- [x] 1.1 State of the repository without blocking the interface (test_status_shows_the_branch_and_the_files; git.h: the work runs on other threads)
- [x] 1.2 Changes view: stage, unstage, discard with confirmation, commit (test_workbench.SourceControlTest: test_file_is_staged_unstaged_and_committed, test_discard_asks_first)
- [ ] 1.3 Side by side and inline diff — open: in pull request 3: test_clicking_change_opens_diff_and_toggles_inline_and_opens_file
- [ ] 1.4 Marks of changed lines in the editor — open: in pull request 3, without a test; it compares in the thread of the window and keeps old marks after a commit
- [ ] 1.5 Branch: show, create, switch; pull and push — open: in pull request 3: test_branch_create_switch_and_history_show_commits; pull has no test, no cancel and no time limit; push is Push All (test_push_all)
- [ ] 1.6 History of a file and of the repository — open: in pull request 3: test_history_commit_expands_files_and_opens_diff for the repository; the history of a file has no test
- [ ] 1.7 Tests on a repository made for them — open: missing for the marks, pull and the history of a file

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
