# Agents that belong to the editor, for any model

Status: step 1 is built (`agent/own_agents`, `remote/agent_operations.cpp`): the tools, the report, the queue, the rows, closing and reopening the parent, going on after a restart, and which maker is told what. The rest is in "Still open". What was not tried is marked (?).

Today each maker runs its own agents and tells of them in its own way, or not at all. Here the editor runs them: the model asks with a tool, and the editor starts, shows, keeps, resumes and stops the agent, and delivers its report. First for Kimi, Grok and MiniMax.

## An agent is a conversation

An agent is a normal `Conversation` in `m_tabs`, with a parent (`m_parent`) and no open document. Anything smaller would build resuming, limits, questions, tokens and stopping again.

- **There already:** `OpenHelper` opens one without taking the focus; `Saved`/`Restore` bring it back after a restart; `Relay`/`SendRelayed` deliver and wake; its `Id()` (`m_id`) ties it to its parent. `m_briefId` cannot: a fork and a handoff copy it. The same id, which only the server of that conversation has, proves who called.
- **Not `m_isHelper`:** that belongs to the steps of the supervisor and switches `KeepWorking` off, the return of a limit too.
- **Rows in the panel** are worked out from the tabs and not written in the timeline of the parent, which ends the rows it does not know. `FollowTabs` leaves agents out. `OwnAgents::RowsOf` gives the rows: those that work or wait, and for 5 minutes those that ended. Kimi tells no tokens of input and output, so its row says how full the context is. A click opens the agent in a tab, and closing that tab leaves it at work.

## Tools

| Name | Fields | Answer |
|---|---|---|
| `agent_start` | `name`, `task`, `read_only?`, `model?` | `{id, state}` at once, and "end your turn; the report comes by itself" |
| `agent_status` | `id?` | state, last sign, tokens; with `id` the report, which then counts as delivered |
| `agent_message` | `id`, `text` | delivered or queued; wakes one that is done |
| `agent_stop` | `id` or `all` | state |

- No tool waits: how long Kimi and Grok let a tool run is not known.
- A parent that rests gets the report as a new turn. A parent at work reads it in between (Claude Code) or at the end of its turn (ACP).
- The report is what it said after its last tool, or else the last that it said. The message has its first 6,000 letters and says when there are more; `agent_status` gives all of it, of which 24,000 are kept.
- Each message is a turn of the parent. So a report waits up to `agent.join-messages` (30 seconds) while others are at work or in the queue, and that of the last one takes all along at once. One that the parent reads with `agent_status` in that time does not come again.
- The effect is `Reads`, as for `hand_in`, or each start becomes a question. The names go in `ALSO_FOR_OTHERS`.
- `AskerOf` takes the first of two equal requests, so `m_id` goes in the environment of the MCP server.

## Makers

| Maker | How |
|---|---|
| Kimi, Grok | `ShareText` names `agent_start` once, about 85 tokens (`work.md`). No switch found for their own agents (?), so both exist side by side, and the text asks for these |
| MiniMax and all of `HasOtherModel` | `--disallowedTools Agent`. Tried with Claude Code 2.1.337 against a stand-in on localhost: the model does not get the tool, and its request is 7,000 letters shorter. An agent has it neither, so it starts none |
| Claude | Keeps its own; these tools are not listed for it, by the filter of `hand_in` |
| OpenCode | The rule `task` can deny its own |
| Codex | Does not get the server of the editor yet |

## Rights

- The mode is that of the parent and follows it when it becomes stricter. `read_only` is `plan`. Every maker has the same menu: Default, Accept edits, Auto, Plan. A mode of its own that another maker does not know becomes `default`; Auto becomes `acceptEdits` for a model of another company in Claude Code, which has no Auto there.
- What a maker does not have, the editor answers for (`EditorFills`, and `IsSafeUse` in `src/agent/safe_yes`): the agent stays in its usual mode, asks about everything, and the editor says yes to what is safe. That is so for Grok, Kimi and OpenCode where they lack the mode, and for Accept edits of Codex. The rules are code and no model is asked, so it costs no tokens.
  - It has to understand the whole question. A program, an option or a tool that it does not know asks the person.
  - Before the yes come the lock of the supervisor, the trust of the folder and the mode of the parent at this moment.
  - Accept edits: files in the folder, without key files, `.git` and the settings of agents. No commands.
  - Auto: these edits, looking at files, and the commands of a list. `rg` without `--hidden`, `-u`, `--no-ignore` or a glob that finds key files; `grep -r` only in a named folder that holds none. Pushes, installs, downloads into a file and deleting folders ask.
  - The known limit: a build, a test or a script of the project may run in Auto, and what is in it is not read.
- A no without words refuses this one tool of an agent, and the agent goes on in another way. In a conversation of the person it stops the turn. The makers over ACP and Codex hear the no without its words.
- A question of an agent that the maker itself runs stays after the end of the turn, until it is answered.
- A yes never changes the mode of an agent: `setMode` is taken out of its rules, for the buttons and in `Allow`. One that only plans gets a no when it wants to leave its plan, and one with `read_only` whose maker does not take `plan` is ended as failed.
- A question shows as a box over the field of the parent, with the name of the agent and how many more wait; the one that asked first comes first, and a question of the parent goes before all. Only the mouse answers there, and the keys go on writing the message. The tab of the parent is gold, `windows` says that it waits for the person, and no tool and no `window_input` answers. It costs no tokens. Same folder as the parent; the folder has to be trusted, whatever maker.
- An agent starts no agents: the editor refuses and does not list the tools. Only the parent hands in a step.
- `agent.most-agents` counts per window; the rest waits in a queue.

## Cost

A new process, the directives read again and no shared cache. Agents of the makers open a context of their own too; the difference is measured in step 1 with `Assistant::Tokens`. Kept low by: no `ShareText`, no made title, a cut report, a process that ends when done, and `agent_message` to one that knows the matter.

## Sign of life

The conversation of the agent shows its texts and tools, for any maker. In a long command: children and CPU, from the table of the guard; that proves it runs, not that it gets on.

## When something falls

| Case | Effect |
|---|---|
| Program dies | Tried 3 times, then the report "failed" with the reason and the last text |
| Editor restarts | Comes back with the parent and goes on; for ACP and MiniMax the step in hand is lost, as they have no keeper. Without a session it begins again. One that is over starts no program. When the person closed the window, it is stopped |
| Account changes | Follows the parent; if the session is not found there, the task and `BuildHandoff` are sent again |
| Limit | Waits for its return, tells the parent once, starts nothing new on that plan |
| Parent closed | Stops, leaves the tabs, and comes back stopped when the person opens the closed parent again. The parent reads of it with its next message |
| Person stops it | Works for Kimi and Grok too; does not wake the parent |

`KeepWorking` keeps the limit and the retry for agents, without telling them to go on.

## Steps

1. Four tools, report, resuming, rows, ceiling, `setMode` closed: Kimi, Grok, MiniMax. About 500 lines, in a new `remote/agent_operations.cpp` and the conversation. This alone gives most of the use.
2. The question in the parent, stop all, the queue in sight. About 200 lines.
3. Change of account and limit. About 150.
4. CPU of the children in the row. About 120.
5. Codex and OpenCode. About 150 (?).

Tests with `fake_acp.py` and `fake_claude.py`: start, end the turn, the report wakes; a restart in the middle; one over the ceiling waits; an agent that starts an agent; `setMode` refused. Then once with the true Kimi and Grok: a fake that answers sooner than the true program hides the fault.

`TakeSubagent` and `/tasks` stay as long as makers run agents of their own.

## Still open

- Steps 2 to 5. Of step 2 the queue is in sight and there is a button that stops all. The question of an agent is a box in its parent.
- The report in the row: a click opens the agent, where it is the last text.
- `Workflow` of Claude Code starts agents from a script and is still offered to a model of another company. Whether it can start them without `Agent` was not tried (?).
- A conversation of Kimi or Grok that was told of its own agents before keeps that text.
- Nothing was tried with the true Kimi and Grok: whether they take `agent_start` and not their own tool, and what an agent costs beside one of theirs. That needs the plan of the person.

## Decisions of the owner (2026-12-30)

1. Claude keeps its own agents. Look at it again after step 1 was measured.
2. An agent uses the model and account of its parent. Others only from a list in Settings that the person fills; it is empty at first.
3. `agent.most-agents` is 4 in a window, and at most 8.
