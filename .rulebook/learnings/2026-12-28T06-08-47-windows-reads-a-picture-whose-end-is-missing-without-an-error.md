# Windows reads a picture whose end is missing without an error
**Source**: manual
**Date**: 2026-12-28
**Technique**: native-editor
**Check**: test_pictures.DiskTest.test_the_old_one_stays_while_the_new_one_is_written and the half.png and half.jpg cases of BrokenTest
**Proven**: yes
The reader of Windows (WIC) returns success for a PNG that is cut in the middle, and leaves the rest black. A picture that a program is still writing replaced the good one on the screen as a black one. Fix: look for the end of the file by its own format (IEND, FFD9, the size in RIFF) before decoding, and keep the old picture for 2 seconds while the new one cannot be read.