## 1. Implementation
- 1.1 moved word for word to phase4_host-leftovers as 1.1, on 2026-12-28: First commit: src/nexthost/part.h (HostPart, HostBase, HostOperation, HostEvent), the program in build.zig with empty parts for assistant and services, the pipe by folder of settings, hello, status and describe, and the settings of the four specs
- 1.2 moved word for word to phase4_host-leftovers as 1.2, on 2026-12-28: HostLink in the editor, off the thread of the window: starts the host from its copy outside of the job, and the status bar shows that it runs (first thing to see)
- [x] 1.3 Roles by the process of the pipe, and a refusal for each operation that a role does not have (test_host.PipeTest: test_says_how_it_is_and_who_may_ask, test_another_program_does_not_become_a_window_by_saying_so)
- [x] 1.4 report and bye of the windows, the operation windows, and window.crashed (test_host.LifeTest: test_two_windows_have_one_host_and_it_ends_after_them)
- [x] 1.5 Events made from the reports, and events with a wait (test_host.ReportTest: test_a_turn_ends_and_says_how, test_a_question_is_told_with_its_choices; turn.failed, person.answered and account.limit are made too, without a test)
- [x] 1.6 Operations of the host as tools in python/nexteditor_mcp.py (test_host.AgentToolTest: test_the_mcp_server_gives_the_tools_of_the_host)
- 1.7 moved word for word to phase4_host-leftovers as 1.3, on 2026-12-28: nexteditor.exe --bar in main.cpp, and the host opens the bar and the voice again when they fall
- 1.8 moved word for word to phase4_host-leftovers as 1.4, on 2026-12-28: Life: two starts at once, end when nothing needs it, 3 falls in 5 minutes, start with Windows by setting
- [x] 1.9 replace by a newer build, and the way back when the new one does not answer (test_host.BuildTest: test_a_newer_build_takes_the_place, test_a_build_that_ends_at_once_is_left)
- [x] 1.10 Tests: hidden host with --store and --owner, killed host, update while it runs (test_host.py)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — open: goes on in phase4_host-leftovers as 1.5, word for word, since 2026-12-28
- [x] 2.2 Write tests covering the new behavior (test_host.PipeTest, ReportTest, AgentToolTest, LifeTest and BuildTest)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)

<!-- tail-waiver: The documentation box is still open and goes on word for word in phase4_host-leftovers as 1.5, since 2026-12-28. Tests are written and passed. -->
