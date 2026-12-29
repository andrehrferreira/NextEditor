## 1. Implementation
- [x] 1.1 Every window that was cut off comes back, once each (edcbfa7; test_update.ReturnTest and test_update.WorkingWindowsTest)
- [x] 1.2 An editor that the Explorer opened can take a new build (c3dd730; test_new_build_takes_the_place_of_an_editor_that_began_in_its_own_folder)
- [x] 1.3 The installed editor keeps its shortcut in the Start menu (c3dd730; test_update.StartMenuTest)
- [x] 1.4 Who asks for a restart gets the answer before the window closes (1ca6c11; test_answer_arrives_also_when_the_restart_takes_long)
- [x] 1.5 A window where Claude, an agent or a command works asks before it closes (2080d9d; test_closing.ClosingTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/update-and-reopen.md; update-from-the-explorer.md in .rulebook/changes, start-menu.md in .rulebook/changes, answers-on-a-busy-computer.md in .rulebook/changes, ask-before-closing.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
