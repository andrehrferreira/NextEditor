## 1. Implementation
- [x] 1.1 A panel of a mod is a tab that comes back where it was left and does not take the keyboard (edcbfa7; test_mods.PanelTest)
- [x] 1.2 editor.agents() gives the conversations and their agents to a mod (1ca6c11; test_mods.AgentsTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/mods.md; panels-of-mods-as-tabs.md in .rulebook/changes, agents-for-mods.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
