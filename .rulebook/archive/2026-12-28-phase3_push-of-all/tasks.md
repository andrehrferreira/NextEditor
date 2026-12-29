## 1. Implementation
- [x] 1.1 The deepest goes first, and one that fails holds only those around it (c3dd730; test_push_all.OrderTest, test_push_all.HeldTest)
- [x] 1.2 Page and command, and a hook that takes long is followed and can be stopped (c3dd730; test_push_all.PageTest, test_push_all.HookTest)
- [x] 1.3 Claude asks as for a git push, and one yes sends all (c3dd730; test_push_all.QuestionTest, test_push_all.RequestTest)
- [x] 1.4 SSH is used when HTTPS has no login, with one question for the passphrase (c3dd730; test_push_all.HttpsTest, test_push_all.PassphraseTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/push-all.md; push-all.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
