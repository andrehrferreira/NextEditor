# A source saved during a build poisons the shared Zig cache
**Source**: manual
**Date**: 2026-12-28
**Technique**: native-editor
**Check**: tests/test_tools.py ForgetTest; and when a build crashes at start but the diff does not explain it, build once with an own cache before reading code
**Proven**: yes
Cause: zig noted the new text of a header that was saved while a build compiled the old one, so objects with the old layout were kept as right and every later build crashed at start with 0xC0000005, though the same tree opened with a cache of its own. Fix: tools.turn() calls forget_changed(), which drops the notes written since the build began that name a source saved since then. Notes hold paths relative to the project or whole, in either case of letters, so both are compared in one form.