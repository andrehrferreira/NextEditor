# A check waits for a count or an end, never for a state that can pass between two looks
**Source**: manual
**Date**: 2026-12-28
**Tags**: ci, tests
**Technique**: native-editor
**Check**: grep the tests for a wait on a short state (asking, sshAsks) and for waits above 1000 frames; run a class once with the folder of tests 13 characters longer
On the runner of GitHub a frame is long. 'until "asking":true' then ':false' lost 60 s each time, because the state began and ended between two looks. The same for a pause of 1 s, 'wait 3000' frames, sleep(4) before a stop, and an 'until' that never comes, which closes the editor after 60 s. Fix: a counter or the text of the question in the state (rounds, sshQuestion, sshEnded, sshProblem), and 'wait 1000000' to keep a window open. The path of the runner is 13 characters longer too, and ssh cuts the path of a key at 100.