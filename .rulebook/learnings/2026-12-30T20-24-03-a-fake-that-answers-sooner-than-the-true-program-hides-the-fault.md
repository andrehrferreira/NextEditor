# A fake that answers sooner than the true program hides the fault
**Source**: manual
**Date**: 2026-12-30
**Technique**: native-editor
**Check**: test_links.py KimiTasksTest: the result of a background call comes only at its end
Cause: fake_acp.py sent the result of a background call of Kimi at once; the true Kimi sends it only when the task is over, so the panel lost each agent at the end of the turn while all tests were green. Fix: take the order and the time of the messages from the source or a true run, not only their form.