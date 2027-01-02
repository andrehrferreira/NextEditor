# A test that waits for the prompt of Git Bash needs MSYSTEM
**Source**: manual
**Date**: 2027-01-01
**Technique**: testing
**Check**: Before a push with new tests that start a shell or look for a program: run them once from PowerShell (Remove-Item Env:MSYSTEM), not only from Git Bash. GitHub also has docker.exe in System32.
Cause: every run here starts from Git Bash, which gives MSYSTEM=MINGW64 to its children; on GitHub the tests start from PowerShell, and the prompt says MSYS. Two tests were red only there. Fix: the test sets the variable itself.