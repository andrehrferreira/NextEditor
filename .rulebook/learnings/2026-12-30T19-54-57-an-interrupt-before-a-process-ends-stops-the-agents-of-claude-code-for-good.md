# An interrupt before a process ends stops the agents of Claude Code for good
**Source**: manual
**Date**: 2026-12-30
**Technique**: native-editor
**Check**: test_agent.py: change of account with two agents at work; the fake marks agents that an interrupt stopped
Cause: 'Change now' of the account sent an interrupt, and Claude Code marks all agents in the background as stoppedByUser, so SendMessage refuses to resume them. Fix: end the process as a restart does, without an interrupt; the next process is told which agents to resume. 'Send now' and Esc still interrupt.