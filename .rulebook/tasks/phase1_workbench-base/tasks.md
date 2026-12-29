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
- [ ] 1.11 screenshot shown to the operator — open: no proof found that the operator saw one; docs/images/hero.jpg can be shown

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — open: README and docs/architecture.md are there; the fragment workbench-base.md comes with pull request 3
- [x] 2.2 Write tests covering the new behavior (test_workbench, test_terminal, test_session)
- [x] 2.3 Run tests and confirm they pass (the same run)
