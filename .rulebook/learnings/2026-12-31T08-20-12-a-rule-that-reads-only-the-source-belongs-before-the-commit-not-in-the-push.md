# A rule that reads only the source belongs before the commit, not in the push
**Source**: manual
**Date**: 2026-12-31
**Technique**: release
**Check**: scripts/gate.py --commit prints 'ok rules' before each commit
**Proven**: yes
The push of 13 commits ran 22 minutes and was refused by one test of 0.2 s that reads only src (test_look: the bar of the assistant used ImGui::PushFont in place of PushText). It was committed because the commit runs only build and lint, and the agent ran only its own modules. Fix: scripts/gate.py --commit runs test_look and DeclarationTest too.