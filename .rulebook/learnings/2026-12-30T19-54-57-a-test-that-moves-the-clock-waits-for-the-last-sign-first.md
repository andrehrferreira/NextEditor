# A test that moves the clock waits for the last sign first
**Source**: manual
**Date**: 2026-12-30
**Technique**: native-editor
**Check**: test_work.py RestTest green on GitHub
Cause: on a slow computer (GitHub) the file of an agent was read after the clock had jumped, so the agent seemed to have just moved (probable, stuck-goes-up proves it). Fix: wait for the sign in the state before the jump, never for a number of frames.