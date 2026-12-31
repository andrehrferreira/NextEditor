## 1. Implementation
- [ ] 1.1 First commit: src/nexthost/part.h (HostPart, HostBase, HostOperation, HostEvent), the program in build.zig with empty parts for assistant and services, the pipe by folder of settings, hello, status and describe, and the settings of the four specs — open: built, except the settings keep.*, assistant.* and those of the voice, which come with their parts (was 1.1 of phase4_host-base)
- [ ] 1.2 HostLink in the editor, off the thread of the window: starts the host from its copy outside of the job, and the status bar shows that it runs (first thing to see) — open: built (test_comes_back_after_a_fall_and_no_window_waits), but the status bar shows the host only when it stopped, and host.enabled is off (was 1.2 of phase4_host-base)
- [ ] 1.3 nexteditor.exe --bar in main.cpp, and the host opens the bar and the voice again when they fall (was 1.7 of phase4_host-base)
- [ ] 1.4 Life: two starts at once, end when nothing needs it, 3 falls in 5 minutes, start with Windows by setting — open: two starts, end and 3 falls are tested (LifeTest); the start with Windows has no test and waits for assistant.enabled (was 1.8 of phase4_host-base)
- [x] 1.5 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — proof: the first line of docs/specs/nexthost.md says what is built, and .rulebook/changes/host.md tells of the host; "Not built yet" under Keepers was left to its owner (was 2.1 of phase4_host-base)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
