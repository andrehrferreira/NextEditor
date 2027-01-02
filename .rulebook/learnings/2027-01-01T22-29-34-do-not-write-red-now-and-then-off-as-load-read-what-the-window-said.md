# Do not write red-now-and-then off as load: read what the window said
**Source**: manual
**Date**: 2027-01-01
**Technique**: testing
**Check**: A test that is red now and then: run it 10 times with the old and the new program, keep the whole output of each red run, and force the order of events until it is always red before repairing.
Three causes stood behind tests of ports that were red 4 of 10: (1) free_port took the number that Windows gives next, which other programs take for a moment; (2) a TRUE fault, news handed on before the list they point into, so the notice was lost; (3) a stand-in on Windows deleted a file that the test still wrote, and its thread ended. Fix: free_port of tests/editor.py, hand on news and list under one lock, retry on PermissionError.