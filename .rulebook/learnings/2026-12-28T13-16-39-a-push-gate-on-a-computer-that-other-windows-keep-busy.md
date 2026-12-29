# A push gate on a computer that other windows keep busy
**Source**: manual
**Date**: 2026-12-28
**Technique**: coordination
**Check**: Before git push: the processor is below about 40% and no other window runs builds; otherwise the push waits and the agents do not.
Cause: the pre-push gate ran while other project windows used 60% of the processor; three groups of tests that depend on time failed, and five agents plus the approved update stood still for it. Fix: look at the load and at who causes it before the push; when it is busy, keep the tested build in its own folder (zig-out/ready), let the agents write again, and do the update apart from the push. Run the failed classes alone to tell a fault from the load.