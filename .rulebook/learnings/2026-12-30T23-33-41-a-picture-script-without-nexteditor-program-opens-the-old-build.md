# A picture script without NEXTEDITOR_PROGRAM opens the old build
**Source**: manual
**Date**: 2026-12-30
**Technique**: testing
**Check**: Before a red picture is called a defect, compare the time of the exe it opened with the time of the last build.
Cause: tests/editor.py takes zig-out/bin/nexteditor.exe when NEXTEDITOR_PROGRAM is not set, and that build can be hours old; the new feature then looks broken (the question was not on the Board). Fix: run scripts outside of build_test.py with NEXTEDITOR_PROGRAM=F:/NextEditor/zig-out/gate/bin/nexteditor.exe. Also: clang-tidy proposes json.empty() for json != "", but empty() of a JSON text is always false; ask TextOf(json, name).empty().