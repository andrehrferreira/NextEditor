# 0003. One link per protocol, one timeline for all AIs

**Status:** accepted, 2026-12-27

## Context

The editor must work with the best AIs, with several accounts of each, and change between them without losing the context. Each company ships its own command-line program.

## Decision

- The editor talks to those programs, not to the web APIs. Each program does its own login, and the editor never reads credentials.
- There is one link per **protocol**, not per AI:
  - Claude: stream-json of `claude`.
  - Agent Client Protocol: `gemini --acp`, `kimi acp`, `opencode acp`, and any other agent that speaks it.
  - Codex: JSON-RPC of `codex app-server`.
- Every link gives the same events to the same timeline. The screens do not know which AI is behind them.
- **The MCP server of the editor only shows things to an agent of ACP** (`--looks`, 2026-12-28): the editor asks the person only about the tools of Claude, and another agent decides by itself which of its tools it asks about. Codex gets no server from the editor.
- **Changing account** of the same provider resumes the same conversation from its file, as a new session of the other account. The files of its agents (`<session>/subagents`) get a second name beside the new file, because Claude Code looks for an agent only there. Not for a fork: two conversations would write to the same files. The memory of the project (`projects/<folder>/memory`) stays with each account for now.
- **Changing provider** starts a conversation there with a handoff made from the timeline: the goal, the decisions, the files touched, the open task and the last messages.

- **Another model behind Claude Code** (2026-12-28, an experiment): an account of the kind OpenRouter starts the same Claude Code and sends it to a model of another company. It needs no new link and no handoff, and it is the one place where the editor pays with a key: a program of its own puts it in, and neither the window nor Claude Code has it. See [ai-services.md](../specs/ai-services.md).

## Checked

The options above appear in the help of the versions installed on 2026-12-27: Gemini CLI 0.38.1 (`--acp`), Codex CLI 0.180.0 (`app-server`, marked experimental), Kimi Code (`acp`) and opencode (`acp`). No conversation has been run through them yet.

## Cost

- What an AI cannot do through its protocol is not available in the editor. Each link says what it supports, and the screen hides the rest.
- A handoff between providers is a summary plus recent messages. It is not the hidden state of the other model, so very long conversations lose detail. The old conversation stays open to read.
