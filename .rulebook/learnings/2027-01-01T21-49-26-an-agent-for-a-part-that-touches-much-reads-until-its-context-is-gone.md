# An agent for a part that touches much reads until its context is gone
**Source**: manual
**Date**: 2027-01-01
**Technique**: agent-briefs
**Check**: A brief with more than one of host, page, spec or more than about 8 files to change: cut it, and say how many tokens may go into reading before the first edit.
Cause: the brief of lend-ask gave host, page and spec in one and named whole areas to read, so 156k tokens went into reading and no line was written. Fix: one agent that reads and writes the design with the places (file and lines), then parts of it with a ceiling for reading (40k) and one step that builds first.