## 1. Implementation
- [x] 1.1 The bar drawn from a state in a file, with zoom, contrast and Esc (first thing to see)
- [x] 1.2 The talk: claude with only the tools of the assistant, the line of the windows, a fresh start, notes and account, tried with tests/fake_claude.py
- [x] 1.3 Sentences of the person kept by number, and tell that passes them word for word
- [ ] 1.4 take_order in the window, with the mark by Jarvis, and the text with and without a confirmation
- [ ] 1.5 Global shortcut, icon beside the clock, and the answer about the open windows from their reports
- [ ] 1.6 Confirmation: list of words, project on the bar, click, Enter
- [ ] 1.7 Questions and permissions of the windows on the bar, answered by their id
- [ ] 1.8 News with fixed sentences, by kind, and CI after a push
- [ ] 1.9 Test that a model that claims an approval never gets one through
- [ ] 1.10 nextvoice.exe: microphone, name and mute, with the dot on the bar and the icon; false calls and CPU measured for a day
- [ ] 1.11 Text from speech, confirma with the project, and the voices of Windows; time and errors measured and written in the spec
- [ ] 1.12 The rest of the first commit of the host: the settings assistant.* and those of the voice — open: they come with their parts; all else is built, also keep.* (settings/editor-default.json) (was 1.1 of phase4_host-leftovers)
- [x] 1.13 HostLink in the editor, off the thread of the window: starts the host from its copy outside of the job, and the status bar shows that it runs (first thing to see) (was 1.2 of phase4_host-leftovers)
- [x] 1.14 nexteditor.exe --bar in main.cpp, and the host opens the bar again when it falls (BarLifeTest in tests/test_assistant.py). The voice comes back in the same way with 1.10, which makes it (was 1.3 of phase4_host-leftovers)
- [x] 1.15 Life: two starts at once, end when nothing needs it, 3 falls in 5 minutes, start with Windows by setting (was 1.4 of phase4_host-leftovers)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
