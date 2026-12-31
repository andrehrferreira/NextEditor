# Proposal: phase6_extern-sessions-board

## Why
External AI sessions attached to a window (Kimi Code CLI and others that talk
through the same link) run background agents the owner cannot see: they do
not appear in the agents/conversations panels of the window, and their tries
to put work on the Board are refused with "Only a conversation of this window
puts something on the board". The owner asked, on 2026-12-29, that these
sessions get support: "avisa pra sessao do next pra implementar suporte".

## What Changes
"External session" means a conversation with Kimi, Grok or another agent that
the editor itself starts. A program that runs outside of the editor stays
refused by the board, so that an answer of the person finds its conversation.
On 2026-12-29 the owner also decided that these conversations get send_message
("Liberar mensagens"), and nothing else that changes something.
- its background agents/tasks are listed in the window's agent panel with
  their state (working, done), like the agents of the native conversations;
- the board accepts lines, queue and work from an external session, shown in
  the window with the name of its agent.

## Impact
- Affected specs: host link / assistant / board MCP
- Affected code: the window side of the conversation link and the board MCP
  guard
- Breaking change: NO
- User benefit: one sight of everything at work in a window, native or
  external
