# Tests that run from zig-out/gate/bin stop every queued commit
**Source**: manual
**Date**: 2027-01-01
**Technique**: coordination
**Check**: A queued commit says FAILED build in seconds: build into another prefix; if that is clean, look for programs that run from zig-out/gate. The brief of each agent names its own prefix.
Cause: the commit check installs into zig-out/gate, and Windows does not replace nexthost.exe while a test runs from it, so the build fails in 0-12 s although the tree compiles. Fix: each agent builds and tests in a prefix of its own (zig build --prefix zig-out/mine-<name>, NEXTEDITOR_PROGRAM), gate/bin is only for commits and the push.