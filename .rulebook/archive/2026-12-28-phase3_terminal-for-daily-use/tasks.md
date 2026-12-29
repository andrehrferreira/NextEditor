## 1. Implementation
- [x] 1.1 Menu, button in the left bar, and keys by their place on the keyboard (c3dd730; test_terminal.FindTest)
- [x] 1.2 Search, names, links to files, copy and paste, and a question before a paste of many lines (c3dd730, 5664bd2; test_terminal.UseTest)
- [x] 1.3 The newest PowerShell of 64 bits and the one of the Store are found (c3dd730; test_terminal.PowerShellTest)
- [x] 1.4 Terminals side by side, which come back after a restart (5664bd2; test_terminal.SplitTest)
- [x] 1.5 Signs of two cells, check marks and progress bars (5664bd2; test_terminal.SignTest)
- [x] 1.6 A terminal that a script opens in the first moment has the keyboard (5664bd2; terminal-keys-at-start.md in .rulebook/changes, no test found by name)
- [x] 1.7 Each terminal comes back in the folder where its shell was (1ca6c11; test_terminal.PlaceTest)
- [x] 1.8 Long lines wrap again when the width changes (5664bd2, 322a039; test_long_lines_in_command_prompt, test_long_lines_in_powershell, test_long_lines_in_git_bash)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (terminal-easy-to-find.md in .rulebook/changes, terminal-wraps-splits.md in .rulebook/changes, terminal-keys-at-start.md in .rulebook/changes, terminal-comes-back-in-its-folder.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
