## 0. First: what saves most for everyone, on from the start (directive of the owner, 2026-12-28)
- [x] 0.1 agent.longest-wait: a command of an agent goes to the background after 4 minutes, so that its cache of 5 minutes stays (try first if the hook can set the limit)
- [x] 0.2 The rules for short answers, small reads and handing over in the text that the editor gives to the model, in few words
- [x] 0.3 Mark on an agent over 150 thousand tokens in Work, and the handing over with a file of its state
- [x] 0.4 The meter in the editor: share written again after a lost cache, size of the context, output by kind, before and after (from zig-out/gate/tokens.py)
- [x] 0.5 Offer of the cache of 1 hour for agents in a project that waits much

## 1. Implementation
- [x] 1.1 Page Spending from the files of Claude Code: 7 days by model, kind and size of the context, with the price list (first thing to see) — proof: test_thrift.SpendingTest.test_models_count_by_their_own_prices_and_the_largest_is_first fails on the build of 0b2b3a5 and passes now; the rows were looked at in scale 1 and 2 and in a panel of 300 pixels
- [x] 1.2 agent.compact-at given to Claude Code, the warning at agent.warn-at, and the cost of the next step beside the message box
- [x] 1.3 Offer to begin afresh from the journal after the cache ended or when the task changes — proof: 6 tests of test_thrift.LongConversationTest fail on the build of 0b2b3a5 and pass now; the card and the note were looked at in scale 1 and 2
- [x] 1.4 Long outputs of tools to a file, and messages of agents and windows together — proof: agent.longest-output for commands (bashOutputMaxChars), agent.join-messages for windows; the 5 tests of test_messages.JoinTest fail on the build of 0b2b3a5 and pass now. The notices of agents come from Claude Code and cannot be held
- [x] 1.5 Try which of the hook on Agent and agent.spawn changes the model in the way the editor runs Claude Code — proof: 8 runs of Claude Code 2.1.358 (zig-out/model-hook/r1 to r8): both change it, in the mode that asks and in auto mode; the hook is recommended, and the table with its limits is in docs/specs/model-by-task.md
- [ ] 1.6 The table, with off, only count and on; one week with only count — built (python/nexteditor_model.py, test_model_table, two real runs); open: the week with only count, which begins with the release that has it
- [ ] 1.7 Going up to a stronger model after two failures, with the brief and the error
- [ ] 1.8 Measure of accepted pieces of work, and the page before and after
- [ ] 1.9 judge for the tasks that fit two lines, after judge exists in phase4_ai-services — open: judge exists since phase4_ai-services 1.8, so nothing holds this back

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
