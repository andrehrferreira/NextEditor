## 1. Implementation
- [ ] 1.1 First commit: src/nexthost/part.h (HostPart, HostBase, HostOperation, HostEvent), the program in build.zig with empty parts for assistant and services, the pipe by folder of settings, hello, status and describe, and the settings of the four specs — open: built, except the settings keep.*, assistant.* and those of the voice, which come with their parts
- [ ] 1.2 HostLink in the editor, off the thread of the window: starts the host from its copy outside of the job, and the status bar shows that it runs (first thing to see) — open: built (test_comes_back_after_a_fall_and_no_window_waits), but the status bar shows the host only when it stopped, and host.enabled is off
- [x] 1.3 Roles by the process of the pipe, and a refusal for each operation that a role does not have (test_host.PipeTest: test_says_how_it_is_and_who_may_ask, test_another_program_does_not_become_a_window_by_saying_so)
- [x] 1.4 report and bye of the windows, the operation windows, and window.crashed (test_host.LifeTest: test_two_windows_have_one_host_and_it_ends_after_them)
- [x] 1.5 Events made from the reports, and events with a wait (test_host.ReportTest: test_a_turn_ends_and_says_how, test_a_question_is_told_with_its_choices; turn.failed, person.answered and account.limit are made too, without a test)
- [x] 1.6 Operations of the host as tools in python/nexteditor_mcp.py (test_host.AgentToolTest: test_the_mcp_server_gives_the_tools_of_the_host)
- [ ] 1.7 nexteditor.exe --bar in main.cpp, and the host opens the bar and the voice again when they fall
- [ ] 1.8 Life: two starts at once, end when nothing needs it, 3 falls in 5 minutes, start with Windows by setting — open: two starts, end and 3 falls are tested (LifeTest); the start with Windows has no test and waits for assistant.enabled
- [x] 1.9 replace by a newer build, and the way back when the new one does not answer (test_host.BuildTest: test_a_newer_build_takes_the_place, test_a_build_that_ends_at_once_is_left)
- [x] 1.10 Tests: hidden host with --store and --owner, killed host, update while it runs (test_host.py)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — open: docs/specs/nexthost.md still says "Not built yet", and no fragment tells of the host
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
