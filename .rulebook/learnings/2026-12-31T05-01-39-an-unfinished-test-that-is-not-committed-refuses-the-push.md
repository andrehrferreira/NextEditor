# An unfinished test that is not committed refuses the push
**Source**: manual
**Date**: 2026-12-31
**Technique**: release
**Check**: git status --short tests/ shows no test that is still red before push_all
Cause: the hook before the push runs the full suite on the folder, and scripts/test.py takes every tests/test_*.py that is there at its start, committed or not. An agent wrote test_storage_folders.py, still red, and the push would have been refused after 25 minutes. Fix: before push_all, look at git status for new tests/test_*.py; what is not green yet waits in zig-out/<work>/ and comes back after the push.