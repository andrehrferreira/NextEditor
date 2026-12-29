# A fault of the terminal that comes only sometimes: record the bytes of ConPTY first
**Source**: manual
**Date**: 2026-12-28
**Related Task**: phase3_terminal-line-lost-at-a-resize
**Tags**: terminal, conpty, test
**Technique**: native-editor
**Check**: test_terminal.StreamTest plays the recorded forms with no program and no clock; a new form goes there
**Proven**: yes
Cause: a test with a real shell failed 5 of 10 times and said nothing about where the line was lost. Fix: record what ConPTY sends and the place of each resize, and play it into TerminalScreen alone. The same bytes lose the same line each time, so the cause is read in them: the end of a row of the old size comes after the size message, and equal rows of a log cannot tell how far the screen moved.