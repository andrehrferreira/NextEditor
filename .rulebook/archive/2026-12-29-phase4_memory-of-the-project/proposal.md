# Proposal: phase4_memory-of-the-project

## Why
The notes that Claude Code keeps about a project belong to the folder of one account, so after a change of account Claude knew nothing of them (seen by the coordinator on 2026-12-28).

## What Changes
One folder of notes for each project, the same for all accounts of Claude of the person, filled from those of each account.

## Impact
- Affected specs: none
- Affected code: src/agent/shared_memory, transcripts, claude_link, conversation
- Breaking change: NO
- User benefit: Claude remembers the project with each account
