## 1. Implementation
- [x] 1.1 A conversation lists the windows and sends a message, which arrives also when Claude is off there (cbb2bdd; test_messages.ListTest, test_messages.SendTest)
- [x] 1.2 Messages to and from UzEditor (edcbfa7; test_messages.UzEditorTest)
- [x] 1.3 Only folders that the person trusts, and windows do not talk forever (5664bd2; test_messages.TrustTest, test_messages.RefuseTest)
- [x] 1.4 The text of a message cannot leave its frame (5664bd2; test_messages.FrameTest)
- [x] 1.5 Selected lines, names of files and names of agents cannot leave theirs, and a fork leaves the agents to its conversation (1ca6c11; test_messages.OwnFramesTest, test_fork_leaves_them_to_the_first_conversation)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/messages-between-windows.md; messages-with-uzeditor.md in .rulebook/changes, messages-stay-in-their-frame.md in .rulebook/changes, outside-text-and-forks.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
