## 1. Implementation
- [x] 1.1 Find the cause: in the failed runs the lines 198 and 199 of 200 were missing (test_terminal.WidthTest: test_lines_that_left_the_screen_are_wrapped_too) — proof: the editor lost them, not Windows: it guessed how far equal rows had moved, and took the end of a row that comes after the size message as one of the new size. The bytes of ConPTY, recorded, have every line
- [x] 1.2 Correct it, and run WidthTest 10 times in a row without a failure — proof: WidthTest 20 times in a row, 0 failures (2026-12-28); 50 of 50 recordings of ConPTY keep each line once, 31 of them with changes of the height

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) — proof: .rulebook/changes/terminal-keeps-each-line.md
- [x] 2.2 Write tests covering the new behavior — proof: test_terminal.StreamTest with tests/terminal_probe.cpp: 26 failures with the code of before, 0 now
- [x] 2.3 Run tests and confirm they pass — proof: test_terminal, all classes, on a build of the final code: 0 failures
