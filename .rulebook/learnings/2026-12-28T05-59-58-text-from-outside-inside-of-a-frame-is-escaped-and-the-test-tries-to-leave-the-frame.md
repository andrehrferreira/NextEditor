# Text from outside inside of a frame is escaped, and the test tries to leave the frame
**Source**: manual
**Date**: 2026-12-28
**Tags**: messages, safety
**Technique**: native-editor
**Check**: tests/test_messages.py FrameTest and test_name_of_the_project_cannot_leave_its_place; for a new frame, add its tag to kTags in src/agent/relay.cpp and to TRICKS
**Proven**: yes
Cause: RelayText put the text and the project name of another window between <agent-message> tags as they came, so a text with the closing tag went on as the word of the editor or of the person. An empty name even made the message one of the person. Fix: a mark in front of every line, also after CR, VT, FF, U+0085, U+2028 and U+2029, one more backslash in every known tag, and a name on one short line without quotes. Both can be taken back, so the person still reads what was sent. A closing tag alone is no fence for text that somebody else writes: escape it, or use a mark that nobody outside knows, as the reviews of pull requests do. Python's splitlines also cuts at U+2028 and U+0085, so a check that reads JSON lines splits at the line feed.