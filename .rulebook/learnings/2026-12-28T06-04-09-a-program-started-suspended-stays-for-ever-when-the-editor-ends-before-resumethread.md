# A program started suspended stays for ever when the editor ends before ResumeThread
**Source**: manual
**Date**: 2026-12-28
**Technique**: native-editor
**Check**: After a run of tests no process of a stand-in (fake_forge.py, fake_claude.py) is left whose parent is gone
Cause: RunProgram made the process with CREATE_SUSPENDED and put it in the job of the editor only after that. An editor that ended between the two, while a detached thread asked gh, left a process that never ran and never ended; two were found an hour after the tests. Fix: the job goes with CreateProcess (PROC_THREAD_ATTRIBUTE_JOB_LIST), so the process is in it from its first moment.