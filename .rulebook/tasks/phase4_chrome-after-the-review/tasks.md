## 1. Implementation
- [ ] 1.1 First try in a real Chrome with the person: the command Browser: Connect Chrome, its two boxes, the entry that lets Chrome start the bridge, and the text Not connected (only read in the code so far)
- [x] 1.2 Point 5: a frame that its page draws scaled is judged at the wrong point: place() gives the scale, and meet() refuses the frame when it is not 1 — test_a_frame_that_is_drawn_in_another_size_or_mirrored, passed 2026-12-28
- [x] 1.3 Point 6: the question can name the wrapper ("Saved items") and not what is pressed ("Buy"): riskOf() judges what is at the point first and the wrapper last — test_a_question_names_what_is_pressed_and_not_what_is_around_it, passed 2026-12-28
- [x] 1.4 Point 7: a download that a frame of another site begins after the call ended is not asked about: count as at work until 5 s after the last call. A download that a tab of the agents began is asked about since f3098ce, so look first at what is left — test_a_download_that_a_frame_of_another_site_begins_after_the_call, passed 2026-12-28
- [x] 1.5 Point 8: a page that does not load says "went to another site ... closed": do nothing when frame.unreachableUrl is there — test_a_page_that_does_not_load_says_so, passed 2026-12-28
- [x] 1.6 Point 9: watch() does not look at isStopped, so a tab that opened just before Stop gets the debugger after it. A test of f3098ce looks at a part of it (test_stop_while_the_debugger_is_on_its_way), so look first at what is left — test_a_tab_that_opened_before_stop_gets_no_debugger_after_it, passed 2026-12-28
- [x] 1.7 A tab that goes to a closed site between check() and the debugger in Page.open() gets the debugger for one step. Look first at what f3098ce did about it — test_a_tab_that_goes_to_a_bank_while_the_debugger_is_on_its_way, passed 2026-12-28
- [x] 1.8 Fewer questions without need: "Clear filters", notices about cookies, short links with post, book or call, and arrows without a name — tests/names_that_ask.js, 239 names, passed 2026-12-28
- [ ] 1.9 What a page shows only more than 150 ms after the mouse came is not judged (HOVER in extension/tools.js)
- [x] 1.10 Only buying and deleting ask (owner, 2026-12-28) — SafetyTest, LimitTest and StopTest passed 2026-12-28
- [x] 1.11 Uploads find hidden fields, fields made at the click and boxes to drop on, up to 100 MB — tests/test_browser_upload.py, 11 tests passed 2026-12-28, with files of 10 and 25 MB
- [ ] 1.12 An upload on a real page such as the project editor of ArtStation, in the Chrome of the person
- [ ] 1.13 type gives keys that the page hears, so that a field which searches at keyup finds something
- [ ] 1.14 After a picture of a region nobody clicks beside: the points of the next steps are of the whole page, or the text says which
- [ ] 1.15 New files of the extension: the page with "Load the new files" opens by itself in Chrome. On 2026-12-28 the person reloaded in chrome://extensions, which is no yes, and did not find the button

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
