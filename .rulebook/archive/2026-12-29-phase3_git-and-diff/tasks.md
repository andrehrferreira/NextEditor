## 1. Implementation
- [x] 1.1 State of the repository without blocking the interface (test_status_shows_the_branch_and_the_files; git.h: the work runs on other threads)
- [x] 1.2 Changes view: stage, unstage, discard with confirmation, commit (test_workbench.SourceControlTest: test_file_is_staged_unstaged_and_committed, test_discard_asks_first)
- [x] 1.3 Side by side and inline diff (test_clicking_change_opens_diff_and_toggles_inline_and_opens_file; tests/test_diff.py: follows saves, stage and commit, renames, files that have no lines)
- [x] 1.4 Marks of changed lines in the editor, compared outside of the thread of the window; they follow a commit, a branch and the typing (test_marks_of_the_lines_follow_the_commit, test_marks_follow_the_typing_and_the_branch, test_marks_of_a_file_beside_the_active_one_follow_the_commit, test_large_file_is_compared_beside_the_window, test_two_changes_far_from_each_other_in_a_large_file)
- [x] 1.5 Branch: show, create, switch (test_branch_create_switch_and_history_show_commits); pull with a stop and a limit of time, which only moves the branch forward and says what is in its way (test_pull_brings_the_commits_and_the_history_shows_them, test_pull_never_merges_or_rebases_by_itself, test_pull_says_which_changes_are_in_its_way, test_pull_stops_when_the_person_says_so, test_pull_ends_after_its_longest_time, test_ssh: test_pull); push is Push All (test_push_all)
- [x] 1.6 History of the repository (test_history_commit_expands_files_and_opens_diff) and of a file, also from before it was renamed (test_history_of_the_file_has_the_new_commit, test_history_of_a_renamed_file_has_the_commits_before, test_history_has_only_the_commits_of_the_file)
- [x] 1.7 Tests on a repository made for them (test_workbench.SourceControlTest, tests/test_diff.py; the remote is a bare repository in the folder of the test)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation: docs/architecture.md, .rulebook/changes/git-and-diff.md
- [x] 2.2 Write tests covering the new behavior: test_workbench.SourceControlTest, tests/test_diff.py, test_ssh.test_pull
- [x] 2.3 Run tests and confirm they pass: test_workbench, test_diff, test_ssh, test_code (299) on one build, 29/12
