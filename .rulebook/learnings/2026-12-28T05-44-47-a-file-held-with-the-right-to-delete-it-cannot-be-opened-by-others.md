# A file held with the right to delete it cannot be opened by others
**Source**: manual
**Date**: 2026-12-28
**Tags**: windows, files
**Technique**: native-editor
**Check**: tests/test_reports.py and tests/test_ssh.py read the files of the store with open() while the editor runs
**Proven**: yes
The recorder opened its file with GENERIC_WRITE and DELETE, and shared it for reading. The usual open of Python, and of most programs, does not share the deletion, so Windows refused it with Permission denied. Hold the file without DELETE, close it, and delete it by its path; write a last line first, because the deletion can fail while somebody reads.