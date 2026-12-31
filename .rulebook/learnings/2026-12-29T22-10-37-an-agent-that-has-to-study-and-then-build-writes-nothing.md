# An agent that has to study and then build writes nothing
**Source**: manual
**Date**: 2026-12-29
**Technique**: coordination
**Check**: Before a brief of code: does it point to named functions, forbid whole files and say by which call the first edit is saved?
29/12: three agents in a row (r60 twice, r67 once) used their 150k tokens on reading and handed back a design with no code. Cause: one brief asked for study, design and code, and named whole files. Fix: one agent studies and writes the edits per function to a state file; the next one types them in, with 'write first, first edit within 8 calls, grep the function, never whole files'.