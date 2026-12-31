# While a push runs, nothing in the tree may change, not even src
**Source**: manual
**Date**: 2026-12-31
**Technique**: release
**Check**: Before push_all: git status --short is empty, no agent works in src, tests, settings or python, and it stays so until gate.py ends
**Proven**: yes
The second push of 0.9.0 (18 commits, 2065 tests, 22 minutes) was refused by one test: DeclarationTest reads src from the disk, and two agents had written new settings in src while the suite ran. I had allowed src because the program was already built. The gate checks the tree and not the commit.