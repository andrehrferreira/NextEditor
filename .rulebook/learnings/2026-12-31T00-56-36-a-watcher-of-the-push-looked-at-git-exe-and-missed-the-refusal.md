# A watcher of the push looked at git.exe and missed the refusal
**Source**: manual
**Date**: 2026-12-31
**Technique**: release
**Check**: The watcher names one process of this push, and reports its end for both good and bad.
Cause: git.exe of other windows runs all the time, so 'git still runs' never became false, and the refused push stood unnoticed for 35 minutes. Fix: watch the process whose command line ends in scripts/gate.py, then compare origin/main once; push_state tells the reason. Also run every test class that reads a state text after changing that text: only the full suite found test_mods.