## 1. Implementation
- [x] 1.1 Conversations are tabs, and the work has a column of its own with the steps of each agent (cbb2bdd; test_agent.ChatAndWorkTest, test_agent.AgentStepsInWorkTest)
- [x] 1.2 Each agent keeps its name and its face after a restart (edcbfa7; test_an_agent_that_is_called_again_keeps_its_name_and_its_face)
- [x] 1.3 The summary of a compaction does not show as a message of the person (edcbfa7; test_agent.CompactionTest)
- [x] 1.4 The work shown again after more than a minute does not end the editor (edcbfa7; test_the_steps_come_back_after_a_page_was_open_for_longer_than_a_minute)
- [x] 1.5 The row of faces has only the agents that work, and the steps do not jump (e57f9a7; test_agents_that_ended_leave_no_chip_and_keep_their_steps, test_agent.WorkStaysStillTest)
- [x] 1.6 Commands in the background have a row with their time, silence and output (33c7adf; test_agent.BackgroundTest)
- [x] 1.7 One row over the conversation (33c7adf; test_agent.TopTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (face-of-agents.md in .rulebook/changes, compaction-summary.md in .rulebook/changes, chips-of-agents-at-work.md in .rulebook/changes, background-commands.md in .rulebook/changes, chat-top-one-row.md in .rulebook/changes, work-column-and-login.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
