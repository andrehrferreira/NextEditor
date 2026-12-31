## 1. Implementation
- [x] 1.1 The notes of all accounts come together and nothing is written over (test_shared_memory: test_all_notes_stay_and_the_index_has_each_line_once, test_two_windows_at_the_same_time_bring_each_note_once)
- [x] 1.2 A setting turns it off, and a place that the person or the project chose stays (agent.share-memory; test_a_folder_of_the_person_or_none_wanted_leaves_it_to_claude)
- [x] 1.3 Worktrees and folders of one repository have the same notes, and a stranger does not get them (test_a_worktree_has_the_notes_of_its_repository_and_a_stranger_does_not)
- [x] 1.4 The index stays within what Claude Code loads (test_index_stays_within_what_claude_loads; the real Claude Code 2.1.337 loaded a full one without a request to a model)
- [x] 1.5 An account of another service keeps its own notes (test_an_account_of_another_service_keeps_its_own)
- [x] 1.6 Folders with accents and with long names are found as Claude Code names them (test_folder_with_accents_brings_its_notes and test_agent.HistoryTest; the names were compared with Claude Code 2.1.337)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (one-memory-for-all-accounts.md and conversations-of-folders-with-accents.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (9 tests)
- [x] 2.3 Run tests and confirm they pass (9, and 38 of the areas beside it, on 2026-12-29; the whole suite runs before the push)
