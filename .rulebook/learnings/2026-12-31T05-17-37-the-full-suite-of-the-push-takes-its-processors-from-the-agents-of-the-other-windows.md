# The full suite of the push takes its processors from the agents of the other windows
**Source**: manual
**Date**: 2026-12-31
**Technique**: coordination
**Check**: before push_all with other windows at work: cores in use against cores allowed in the shared job
Cause: all agents of all windows share one job, and with the person at the computer it had 16 of 32 processors, all in use; the 25 minutes of the suite before a push ran in there too, and the owner felt the other windows stand still. Windows that are not in front were in the economy of Windows besides (priority below normal), but their answer time was the same with and without it. Fix: when the owner says it is slow, look first at the shared job (zig-out/gate/job.py: cap, cores, use) and say at once that the suite of this window is part of the load; a push waits for an hour when the owner is not at work in the other windows.