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

The options above appear in the help of the versions installed on 2026-12-27: Gemini CLI 0.38.1 (`--acp`), Codex CLI 0.180.0 (`app-server`, marked experimental), Kimi Code (`acp`) and opencode (`acp`). Of these only Codex has had conversations through its link (below).

Seen on 2026-12-29 with the true programs, only by the start of their protocol, with no message to a model:

- **A mode that never asks is known by its words**, also those of its description: `auto` of Kimi 0.29.2 "decides everything without asking". A mode that only changes files without a question is allowed.
- **Kimi** keeps its account in the folder of `KIMI_CODE_HOME`.
- **OpenCode 1.15.5 asks nothing by itself** in its mode `build`, and `plan` runs commands. So the editor starts it with settings of its own (`OPENCODE_CONFIG_CONTENT`): it asks before it changes a file and before commands, in `build` and in its helpers, and `plan` and `explore` change no file. They go away only when the person starts it in the mode that never asks.
  - `opencode agent list` shows that these win over the settings of a project, also over `"*": "allow"`.
  - What the person forbade for `edit` or `bash` becomes a question too, and a value of that variable from the person does not count.
  - Not covered: an agent that the project or the person defined, with rules of its own. As a mode it does what those rules say. As a helper it starts only after a question. MCP tools and web pages are not asked about.
  - Proven on 2026-12-30 with 1.15.5 through its protocol, where a small local server stood for the model: the question comes before the edit and before the command, and after a no neither happened. The question about a command does not have the command, only the tool told before does, so the editor takes it from there. Not tried: version 2, and a model of a company.
- **Codex 0.180.0** leaves out the field `jsonrpc`. It tells the tokens in `thread/tokenUsage/updated`, where `last` is what the context holds now. A question that was closed elsewhere (`serverRequest/resolved`) goes away, and its `error` is told, also when it tries again.

Seen on 2026-12-29 with conversations through the link: Codex CLI 0.180.0, a ChatGPT plan, the model gpt-5.6-luna and `windows.sandbox="unelevated"` (11 short prompts):

- **Ask before edits**: the question comes with the change in it, and before a command that does more than read. A yes writes the file. After a no Codex goes on without it, also for a command, where its list of answers does not name "decline". A no with stop ends the turn.
- **What was refused** ends with the status `declined`, which the editor shows as not done.
- **Read only: a yes lifts the sandbox of Codex**, and it wrote the file. So in this mode the link says no by itself to every such question, and the person gets none. After that neither a patch nor a command could write. The price is one more request to the model for each no.
- **Auto**: a command and a change in the folder came without a question.
- **Esc with a question open**: the turn ends first and `serverRequest/resolved` comes after it. The item gets no end of its own, so the end of the turn closes it in the editor.
- **A session goes on** after a new start, also in another mode, and Codex knows what was said.
- **A helper of Codex** has a thread of its own, and its messages come on the same line. Its words and its end are not ours: before, its end ended the turn of the person. Its commands and changes are shown. That it works is not shown yet (`collabAgentToolCall`).
- **A request that the editor does not know** (`item/permissions/requestApproval`, seen with an option of Codex that is off by default) gets the error -32601, which Codex takes as a no.
- **The yes to a folder goes on the command line** (`-c projects=...`), also through the batch file of npm. Else Codex writes `trust_level = "trusted"` for the project into the settings of the person. The mode of the editor also counts more than an "untrusted" in those settings: the yes of the card is what the person said last.
- **Esc while a helper works** stops the threads of the helpers too; each one ends as "interrupted" within a tenth of a second.

Seen on 2026-12-29 in a hidden window of the editor, with the same Codex and model:

- The question about a folder, a command with yes and no, read only, Esc in an answer, a handoff from another agent and an account without a login work as with Claude Code.
- **The card of a file edit shows the file and what changes.** Codex sends a patch, a new file or a deleted one, which the link turns into the terms of the tools of Claude Code. Before, the card had neither, and a yes was a yes to anything. Several files, or one that is deleted or moved, are named above their lines.
- **A command stands without the PowerShell that Codex puts around it**, and the card says PowerShell and not bash.
- **The page of the accounts asks `codex login status`** with the `CODEX_HOME` of each account, when it opens and when a login ends, and shows the answer. Codex says it on the line of the errors, and with an API key it adds a part of the key, which is not shown. It uses no tokens. For the other providers no such command was looked into, so their cards say nothing of a login.
- **After a restart** the editor asks Codex for the turns of before (`thread/turns/list`, the 100 newest), because it keeps no text of its own. That starts Codex for each such tab and uses no tokens. Half an answer that was stopped, and an edit that got a no, are not in that record, so they are gone. A session that Codex cannot open again is replaced by a new one, with a notice.
- Not proven: the sandbox `elevated`, a second account that is logged in, pictures, MCP servers of the person, a true edit of several files, and a limit that is reached.

## Cost

- What an AI cannot do through its protocol is not available in the editor. Each link says what it supports, and the screen hides the rest.
- A handoff between providers is a summary plus recent messages. It is not the hidden state of the other model, so very long conversations lose detail. The old conversation stays open to read.
