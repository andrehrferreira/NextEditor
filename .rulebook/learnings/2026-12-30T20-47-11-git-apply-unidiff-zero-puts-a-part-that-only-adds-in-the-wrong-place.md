# git apply --unidiff-zero puts a part that only adds in the wrong place
**Source**: manual
**Date**: 2026-12-30
**Technique**: coordination
**Check**: after a commit in parts: git show HEAD, each added line stands where it stands in the tree
Cause: with some parts of a file left out, git apply goes by the new line number, so lines land further down; commit c4e6cad did not build although its gate was green, because the gate builds the tree and not the index. Fix: zig-out/gate/split.py writes the text of the index itself by the old line numbers and checks what it takes away.