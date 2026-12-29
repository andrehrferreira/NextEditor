## 1. Implementation
- [x] 1.1 Emoji in colour in the chat, the question with its preview, the board and the code (test_agent.EmojiTest.test_emoji_are_drawn_in_their_colours, which fails on 30276b0; the pictures of all four places were looked at)
- [x] 1.2 A window without emoji does not open the font of Windows (EmojiTest.test_font_of_windows_is_opened_with_the_first_emoji)
- [x] 1.3 The text keeps every part of an emoji when it is copied, and a click in the code finds its place (EmojiTest.test_copied_text_keeps_every_part_of_an_emoji, test_click_in_code_finds_its_place_among_emoji)
- [x] 1.4 Start time and memory measured against the version before (median of 10, without emoji: start 321 to 313 ms, private memory 67.0 to 67.3 MB; within the noise)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (emoji.md in .rulebook/changes, one phrase in docs/architecture.md)
- [x] 2.2 Write tests covering the new behavior (4 tests; the computer without the font of Windows was tried by hand and has no test)
- [x] 2.3 Run tests and confirm they pass (59 tests of the areas that it touches passed on 2026-12-29; the whole suite runs before the push)
