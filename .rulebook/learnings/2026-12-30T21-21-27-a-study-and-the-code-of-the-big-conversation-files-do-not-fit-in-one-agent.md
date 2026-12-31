# A study and the code of the big conversation files do not fit in one agent
**Source**: manual
**Date**: 2026-12-30
**Technique**: coordination
**Check**: the brief of an agent that changes src/agent names functions and lines, and one part only
Cause: five agents in a row (send-now 1 to 3, own-agents-1, code-editor) reached 150k tokens before the C++ was begun, because conversation.cpp (1950 lines) and assistant_view.cpp (1277) were read in large pieces. Fix: one agent only studies and leaves a design per function with line numbers; the next one gets it with 'write the first function within eight calls' and one part of the work. Splitting these files (r19) removes the cause.