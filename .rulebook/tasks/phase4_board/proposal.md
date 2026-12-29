# Proposal: phase4_board

## Why
The owner, 28/12: 'eu gostei mutio desse mod [of another project] acho q ele deve ser padrao do next'. A project of theirs has a board, made as a mod: what waits for the person, with buttons to answer, the agents at work and the queue. Who follows several agents sees at once what is asked and what comes next. Today each project needs its own copy of the mod, a file that Claude writes, and a program in the background that waits for the answers.

## What Changes
The board is a part of the editor, for every project and every person who uses it, without a mod. The agents at work fill themselves in from what the editor knows. Claude gives what waits for the person and the queue with one tool. An answer of the person goes to the conversation that asked, as a message of the person.

## Impact
- Affected specs: none
- Affected code: src/agent/board.*, src/ui, src/remote, python/nexteditor_mcp.py, settings
- Breaking change: no
- User benefit: The person sees what waits for them and answers with a click, in every project
