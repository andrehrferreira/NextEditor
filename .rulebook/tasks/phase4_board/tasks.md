## 1. Implementation
- [x] 1.1 The board as a tab, with the look of the mod: the band of what waits for the person, the box with ready answers and a field, the agents with their faces, the queue (first thing to see, picture at 100% and 200%). Proof: zig-out/board-native/board-100.png and board-200.png, from a hidden editor with invented data (zig-out/board-native/shots.py), 28/12
- [x] 1.2 The agents at work come from the editor by themselves, for all conversations of the window, and cost no tokens. Proof: test_agents_at_work_come_by_themselves
- [x] 1.3 A tool board in the MCP server: waiting (id, text, detail, options, what to look at), queue, and lines of its own such as numbers; it changes only what is given, and is kept by project outside of the project folder. Proof: test_it_shows_what_a_conversation_gives, test_only_the_lists_that_are_given_change, test_mistake_changes_nothing, test_it_comes_back_after_a_restart (nothing in the folder of the project)
- [x] 1.4 An answer goes to the conversation that asked, as words of the person, together with others of the same moment; a conversation at work reads it without a new turn. An answer can be changed. Proof: test_answers_of_one_moment_go_as_one_message, test_enter_sends_an_own_text, test_answer_can_be_changed, test_conversation_at_work_gets_the_answer_once
- [x] 1.5 Only the person answers: no tool, no mod and no window_input can press an answer, with a test for each. Proof: the 6 tests of OnlyThePersonTest: tool, window_input, conversation, mod (its refusal is in the log), steps with the accounts of the person, a program that is no conversation
- [x] 1.6 What it costs is in the spec: bytes of the tool, one wake for an answer, no waiting program; nothing is sent when nothing changed. Proof: docs/specs/board.md: 1,112 bytes measured from --operations, one message for the answers of a moment (test_answers_of_one_moment_go_as_one_message), and the tool answers only ok
- [x] 1.7 A setting turns it off; a number on its icon says how many wait; it opens by itself only the first time that something waits. Proof: test_without_the_setting_there_is_no_board, test_number_on_the_icon_says_how_many_wait, test_it_opens_by_itself_only_the_first_time_and_not_while_the_person_types
- [x] 1.8 Comes back after a restart with what was typed and answered. Proof: test_it_comes_back_after_a_restart, test_answer_that_the_editor_closed_over_goes_out_later
- [ ] 1.9 The two mods that exist go over to it, and a mod can add a button to it, such as to open a program of the project
- [x] 1.10 Documentation and changelog fragment. Proof: docs/specs/board.md, docs/specs/mods.md, README.md, .rulebook/changes/board.md
- [x] 1.11 Tests of each point. Proof: tests/test_board.py, 22 tests, all passed on 28/12
- [x] 1.12 All tests pass — 28/12: board 22 of 22; agent, look, control, mods and tools 219, with 2 faults of the tests themselves corrected (McpTest saw the Chrome of the person, the menu test ended before its last request was written) and passed after it

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits). Proof: as 1.10
- [x] 2.2 Write tests covering the new behavior. Proof: as 1.11
- [x] 2.3 Run tests and confirm they pass — see 1.12
