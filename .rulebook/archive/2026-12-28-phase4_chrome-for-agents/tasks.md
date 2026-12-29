## 1. Implementation
- [x] 1.1 An agent opens pages, reads, clicks, types, takes pictures and records a GIF (1ca6c11; test_browser.UseTest)
- [x] 1.2 Only the tabs of the group, no closed sites, no secret fields, and a question before buying, sending, uploads and downloads (1ca6c11; test_browser.LimitTest)
- [x] 1.3 Stop works in the middle of a step and stays after a restart (1ca6c11; test_browser.StopTest, test_browser.RestartTest)
- [x] 1.4 Several windows share one Chrome (1ca6c11; test_browser.SharedTest, test_browser.EndTest, test_browser.BridgeTest)
- [x] 1.5 The three blocks and point 4 of the third safety review, each with a test (f3098ce; test_what_is_under_our_own_button_is_asked_about, test_buttons_made_of_plain_parts_ask_too, test_enter_asks_in_a_message_to_a_team_named_search, test_a_button_that_comes_with_the_mouse_is_asked_about)
- [x] 1.6 The command Browser: Connect Chrome installs it (f3098ce; seen only up to its first box, the rest is open in phase4_chrome-after-the-review)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/browser.md; browser-of-the-person.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
