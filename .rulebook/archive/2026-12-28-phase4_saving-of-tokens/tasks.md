## 1. Implementation
- [x] 1.1 A command of an agent goes to the background after 4 minutes, before its cache ends (1ca6c11; test_thrift.LongestWaitTest)
- [x] 1.2 An agent over 150 thousand tokens is marked and asked to hand over (1ca6c11; test_thrift.HandOverTest)
- [x] 1.3 Short rules for the model, and the cache of 1 hour as a choice (1ca6c11; test_thrift.ThriftyStartTest)
- [x] 1.4 The page Spending shows the last 7 days against those before (1ca6c11; test_thrift.SpendingTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/model-by-task.md; agents-that-spend-less.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
