## 1. Implementation
- [x] 1.1 build.zig that builds nexteditor.exe with warnings as errors
- [x] 1.2 app: App, documents, commands and program start without scene, game or project code
- [x] 1.3 ui: workbench with title bar, activity bar, side bar, tabs, bottom panel, agent column and status bar
- [x] 1.4 code: open, edit and save any text file of the folder
- [x] 1.5 terminal: default shell, PowerShell, cmd, Git Bash and WSL
- [x] 1.6 agent: Claude conversations and accounts working in the open folder
- [x] 1.7 settings: defaults and page without engine options
- [x] 1.8 plugins and remote: remove the scene protocol, keep commands, panels and the control channel (test_control, test_plugins)
- [x] 1.9 basic explorer with the folder tree
- [x] 1.10 tests that open the real editor pass (621 tests passed on 2026-12-28, zig-out/gate/whole.log)
- 1.11 moved word for word to phase3_workbench-leftovers as 1.1, on 2026-12-28: screenshot shown to the operator

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (README.md, docs/architecture.md and CHANGELOG.md, fac03db)
- [x] 2.2 Write tests covering the new behavior (test_workbench, test_terminal, test_session)
- [x] 2.3 Run tests and confirm they pass (the same run)
