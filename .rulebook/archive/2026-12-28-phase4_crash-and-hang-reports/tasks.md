## 1. Implementation
- [x] 1.1 A recorder in each window, and a report while a window hangs (5664bd2; test_reports.RecorderTest, test_reports.HangTest)
- [x] 1.2 The next start tells of a crash, of an end from outside and of a computer that went off, with facts apart from guesses (5664bd2; test_reports.LookBackTest)
- [x] 1.3 No secret is in a report, and old reports go away (5664bd2; test_reports.SecretTest, test_reports.CleaningTest)
- [x] 1.4 A window that hangs does not hold the search for the others, and an ended editor is not told as a broken one (322a039; test_control)
- [x] 1.5 A window without a store leaves the reports of others alone (8ad31f1; test_reports.CheckTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/reports.md; crash-and-hang-reports.md in .rulebook/changes, server-says-what-the-report-says.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
