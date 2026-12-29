# Proposal: phase3_terminal-line-lost-at-a-resize

## Why
When the terminal gets another width right after long output, a line can be lost. The test of it failed 5 of 10 runs in a row on 2026-12-28.

## What Changes
Find why lines are missing at a change of width and correct it. The terminal itself is phase3_terminal-for-daily-use, in .rulebook/archive.

## Impact
- Affected specs: none
- Affected code: none
- Breaking change: NO
- User benefit: none
