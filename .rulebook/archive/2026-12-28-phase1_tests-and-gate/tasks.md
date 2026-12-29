## 1. Implementation
- [x] 1.1 Objects of a source that was saved while a build ran are forgotten, so a later build does not crash (5ca7020; test_tools.ForgetTest)
- [x] 1.2 Builds and tests of one folder wait in a fair queue (1ca6c11; test_tools.TurnTest)
- [x] 1.3 A group that failed before a push runs once more, alone, and what passed only then is said and listed; the CI has no second time (672b6ff; scripts/test.py, no test of its own)
- [x] 1.4 Tests wait for a file that a program of theirs still holds, and for a window that is busy (f4bac6a, 781ede8)
- [x] 1.5 The picture tests run on a computer that cannot read WebP (29e90fd; test_pictures)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (not visible to the person who uses the editor, so no fragment; the texts of the commits say it)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
