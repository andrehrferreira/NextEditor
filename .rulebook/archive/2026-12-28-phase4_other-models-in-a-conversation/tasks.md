## 1. Implementation
- [x] 1.1 A conversation gets its answers from the chosen model, and the others stay with Claude (1ca6c11; test_other_models.ConversationTest)
- [x] 1.2 The key is only in a program of its own, which lets nothing through without the token of a conversation (1ca6c11; test_other_models.AddressTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/ai-services.md; models-of-openrouter.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
