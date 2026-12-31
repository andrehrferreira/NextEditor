# The model for each task, and shorter conversations

Built: the levers for agents that wait (Lever 0), the text for the model, the page Spending, and the table of models for agents, which only counts for now. The rest is not. The table and the measures are in the [host](nexthost.md), as a part of the [services](ai-services.md).

## Goal

Spend fewer tokens for the same work, and know it by a number.

## Where the tokens go

Measured on the computer of the author, 7 days until 2026-12-27, from the files of Claude Code. Weights: input 1, cache written 1.25, cache read 0.1, output 5. They are an assumption.

| | Share |
|---|---|
| Opus: agents 54%, main conversations 42% | 96% |
| Fable | 3% |
| Sonnet and Haiku | under 1% |
| Requests with a context of 200 to 400 thousand tokens | 63% |
| 100 to 200 thousand | 28% |
| Under 100 thousand | 9% |

Cache read is 56%, cache written 27% and output 18%. By the [price list](https://platform.claude.com/docs/en/about-claude/pricing), Opus 5.5 and 5.6 read the cache for 0.05 of the input, and not 0.1: with that the same tokens give about 38%, 37% and 25%. How the limit of a plan counts them is not published, so the measure has to look at the limit itself too.

**Two levers.** Opus costs 2 times Sonnet and 40 times Haiku 5.5 (up to 100 thousand tokens in a request), so agents on a cheaper model save at most half of what moves to Sonnet: if all the agents moved, 27% of the total, and only a part of them should. Long conversations are the bigger one: every step reads the whole conversation again.

## The rule

The editor saves tokens by itself, for everyone who uses it. Nobody has to know how a cache works or write rules for the models. So:

- It is on from the start, and each part can be turned off.
- What the editor can do for sure (a hook, a limit, a setting of Claude Code) comes before what it can only ask of the model in a text.
- It never makes the work worse to save: hard code, security and review keep their model and effort.
- Each part shows what it saved, by the same measure before and after.
- A new feature that writes to a conversation says how many tokens it adds, and how often.

## Lever 0: agents that wait

The largest waste of the [measure of 2026-12-28](../analysis/token-use/01-where-the-tokens-go.md): the cache of an agent lasts 5 minutes. One that waits longer for a command pays its whole context again, at 25 times the price of reading it. It was 16% of everything in two days, and 39% in a project whose agents wait for builds.

| When | What the editor does | Setting |
|------|------|------|
| An agent starts a command that asked for more than 4 minutes | The `PreToolUse` hook answers with a `timeout` of 4 minutes (`updatedInput`). Claude Code then lets the command go on in the background and tells the agent, which keeps its cache. A command with a shorter time, one that is in the background already, and the main conversation, which has a cache of 1 hour, stay as they are | `agent.longest-wait` |
| That command | The same answer adds one sentence, about 40 tokens: wait for the end in calls of at most 4 minutes, and do not end the turn before it | the same |
| An agent passes 150 thousand tokens | Its tokens are gold in Work, and it is told once, with about 80 tokens, to write its state into a file and to hand back, and again when it grew by a third of that. The text of the main conversation says to begin a new agent with that file | `agent.hand-over-at`, 0 is off |
| The project waits much, by the page Spending | The page offers the cache of 1 hour for its agents (`CLAUDE_CODE_SUBAGENT_PROMPT_CACHE_TTL`) when the last 7 days would have cost at least 5% less with it. It saved 29% where agents wait, and cost 3% more where they do not, so it is never the default. With it no command is held back | `agent.hour-cache` of the project |
| Several agents build in one folder | They wait by order of arrival, and the one that waits is told its place. **Not built** | |

### What was tried

With Claude Code 2.1.358 and Haiku on 2026-12-28, a limit of 8 s, and a command of 25 s that asked for 10 minutes:

- The hook changed the limit for an agent in the mode that asks and in auto mode. The result was "Command did not complete within its 8s timeout and was moved to the background", and the command went on.
- An agent in the background that ended its turn was woken by the notice at the end of the command.
- **An agent that the answer waits for loses the command when it ends its turn.** Claude Code tells it so, and the sentence of the editor says it too.
- An agent that only waits for the notice of a command of more than about 9 minutes loses its cache all the same. That is why the sentence asks it to look again. **Not tried with the real program**: that agents do what the sentence says.
- `BASH_MAX_TIMEOUT_MS` is not used. It holds for the main conversation too, and it is never less than `BASH_DEFAULT_TIMEOUT_MS`, 2 minutes.
- [The documentation](https://code.claude.com/docs/en/hooks) says that auto mode can refuse a call that a hook changed. It did not in the one run in auto mode. If it does, the agent asks again and goes on.

## Lever 1: shorter conversations

What the editor does by itself:

| When | What |
|------|------|
| Always | Shows the size of the conversation beside the message box, and what the next step costs only for reading it: 5% of the size. In a narrow panel the cost goes first and then the size |
| At about 497 thousand, 33 thousand before `agent.compact-at`, 530 thousand | Claude Code sums the conversation up and goes on in the same tab, by itself. The editor gives it the number as [`autoCompactWindow`](https://code.claude.com/docs/en/model-config) in `--settings`, so it wins over the files of the person, and it counts for the agents too. See below |
| The output of a command is longer than `agent.longest-output`, 12 thousand letters | Goes to a file, and the model gets its start and the place of the file. Claude Code does it by itself, with `bashOutputMaxChars` in the same `--settings` (from 2.1.261 on), for a command that worked |
| Messages of other windows arrive one after the other | They wait `agent.join-messages`, 30 s, and go in together, because each one alone makes the model read everything again. What the person writes never waits, and takes along what does. The notices of agents come from Claude Code itself, so the editor cannot hold them. See [messages between windows](messages-between-windows.md) |

**It never stops to ask.** Decided by the owner on 2026-12-29: no card, no question and never a new conversation. A conversation sums itself up at about 500 thousand tokens and goes on. Before, a card offered to begin afresh from 120 thousand tokens on, after a long pause and when the work was done. It is gone, with its settings `agent.warn-at` and `agent.fresh-at`: a file that still has them is read as before, and they do nothing.

**When it sums up.** Tried with Claude Code 2.1.337 against a server of a script: with 530 thousand and Opus 5.6 there was no summary at the message after 490 thousand, and one at the message after 498 thousand. A model with less room sums up before its own room is full: with the same number and Haiku 4.5, which has 200 thousand, it came after 168 thousand. In the middle of a task the summary comes between two steps, and the next step follows in the same turn with no message of the person. 0 leaves the size to Claude Code, which then sums up at about 367 thousand, and it takes no window under 100 thousand.

**What 530 costs.** More than the own size of Claude Code. The owner chose it: a conversation keeps more of what it knows. Each step reads all of the conversation for 5% of its size. By calculation, the last step before the summary costs:

| `agent.compact-at` | Sums up at about | New input for reading, for each step at the end |
|---|---|---|
| 200, the default before | 167 thousand | 8.4 thousand |
| 0, the size of Claude Code | 367 thousand | 18.4 thousand |
| **530, the default** | 497 thousand | 24.9 thousand: 35% more than with 0, and 3 times that of 200 |

It saves summaries, each one a request that reads all once and writes the new start to the cache. How much of the price that gives back is not measured. After a pause of more than an hour the cache of a main conversation [is gone](https://code.claude.com/docs/en/prompt-caching), and the next message pays for all of it as new. The number counts for agents too. An agent is asked to hand over at `agent.hand-over-at`, 150 thousand, and one that goes on all the same can grow to the same 497 thousand. Who wants to spend less makes the number smaller.

**What the summary keeps.** `python/nexteditor_keep.py` is a hook `PreCompact` of the kind command, in the same `--settings`. What it prints goes into the order for the summary; for an answer through the protocol of the editor nothing says so. It prints the open requests of the journal of Rulebook in the words of the person, with how far each one is, in at most about 3,000 letters: about 800 tokens, once for each summary. It asks no model. Without a journal, and for an agent, it prints nothing. The rules and decisions come back after the summary by the hook of Rulebook itself.

What the editor tells the model, in its own text (`agent.save-tokens`, about 135 tokens in the cache of each request, so about 7 tokens of new input for each step; agents do not get it): answer the person with results, decisions and problems, and one line for a mere notice; read the lines that are needed and not the whole file; keep a script that runs twice in a file; give an agent the goal and the names of the files, not their content; an agent gives back under 200 words, and the rest in a file; wait for an event and do not ask "is it done".

Nothing is lost by a compaction that the journal has. What is not there can be, and the summary also comes in the middle of a task: Claude Code does not wait for its end.

### The page Spending

In the menu of a conversation: the last 7 days beside the 7 days before them, for this project or for all. It shows what was written again after a lost cache, the agents, the length of the conversations and the kinds of output. The numbers come from the files of Claude Code in the folders of the accounts, by the weights of the [measure](../analysis/token-use/01-where-the-tokens-go.md), so they are for comparing and are not a bill.

- Only sizes and names of tools are taken, no text, and nothing is sent.
- The files can have many GB. Up to 3 threads that come after the window read them, only when the page opens, and begin each file at the first day that counts.
- A request that a fork has too, or a conversation that was carried to another account, counts once.

## Lever 2: the model for each task

### Where a choice is worth it

| Place | Choice |
|-------|--------|
| **An agent when it starts** | The best place: it begins with an empty context, so another model loses nothing |
| **A new conversation** | The table suggests, the person sees it in the box and changes it there |
| **Work for another provider** | `ask_model` and `judge`: a question with an answer. Not the changes of files, until there are links to other agents ([0003](../decisions/0003-agent-providers.md)) |
| **A conversation in the middle** | Not done. [Each model has a cache of its own](https://code.claude.com/docs/en/prompt-caching), so the next step reads everything as new. Only together with a compaction, or by the person |
| **Effort** | Can go down for simple work: on the newest models the cache stays |

### The table

The person edits it. The first line that fits is used.

| Kind of work | Known by | Begins with | Goes up to |
|--------------|----------|-------------|------------|
| Search, read, list, summarize | type `Explore`, or words | Haiku | Sonnet |
| Documentation, changelog, texts | words, or only `.md` files | Sonnet | Opus |
| Tests, running and repairing them | words, or files of tests | Sonnet | Opus |
| Mechanical change in many files | words | Sonnet | Opus |
| Feature, repair | the rest | Opus | Fable |
| Architecture, bug that came back, review of something risky | words, or went up | Fable | the person |
| Yes or no, one of a few, order by importance | `judge` | Jev | Haiku |
| A second opinion | `ask_model` | another provider | — |

Who decides: a model that the person named, always; then the table; then, for a task that fits two lines, one question to Jev. A small model never decides for a whole project, and no request waits more than 1 s for a choice: without an answer it is the line "the rest".

The editor applies it with a hook on the tool `Agent` that changes its `model` (`updatedInput`), or with [`agent.spawn`](https://code.claude.com/docs/en/plugins/mods/overview), which also sees an agent that comes back. Both work in the way the editor runs Claude Code. **The hook is the one to build.**

Tried with Claude Code 2.1.358 on 2026-12-29: 8 short runs, the conversation with Sonnet, the agents changed to Haiku. The proof is the model in the messages of the agents. The settings and hooks of the person were not loaded.

| | Hook on `Agent` | `agent.spawn` of a mod |
|---|---|---|
| Changes the model, in the mode that asks and in auto mode | yes | yes |
| The call names a model, or the type of the agent fixes one | the hook wins | the mod wins |
| Question to the person | none | none |
| Check of auto mode | runs again for each call that was changed: 2.8 to 4.2 s, and about 700 new tokens and 10 thousand from the cache. None for a call that stays as it is | does not run |
| Own time, without that check | 1 ms | 16 to 30 ms |
| Tokens added to the conversation | 0 | 0 |
| Agent started by an agent | seen, with `agent_id` | seen, with `parentAgentId` |
| Agent that comes back through `SendMessage` | not seen, and it keeps the changed model | seen with `resume`, but the model cannot be changed (documented) |
| Effort | can be changed in the same answer | cannot. The event `tool.call` can, but then the check of auto mode runs as well |

The hook needs no plugin beside the editor, the table stays in the editor, and auto mode sees the call that really runs. Its rules:

- Answer with `updatedInput` only when the table chooses another model, because only a changed call is checked again.
- A call that names a model stays as it is. The hook cannot tell whether the person or the conversation named it.
- The input of the hook does not say that the type of the agent fixes a model. The editor has to read that from the definition of the type, or it overrules it.
- The conversation file keeps the call as the model wrote it. What an agent really used is in its own messages.

Not tried: the hook together with hooks of the person, a fork (it always inherits, by the documentation), agents of a workflow, and agents in the background.

Three positions of `agent.model-table`: **off**, **only count** (says what it would have chosen, changes nothing) and **on**. It begins with "only count" for a week.

#### What is built

`python/nexteditor_model.py`, a hook `PreToolUse` on `Agent` of the kind command, in the `--settings` of the editor. The position and the table count from the next start of Claude Code. An account of another company gets no hook.

- **The lines**: searches (Haiku), documentation, tests and mechanical changes (Sonnet). Each has a setting, `agent.model-search`, `-docs`, `-tests` and `-mechanical`, with "As it is" to leave it out.
- **It only goes down.** The line "the rest" keeps the model, and so does the one for architecture, where the table above names Fable: that would cost more. Going up is not built.
- **The words** are those of the description, in English and Portuguese. Each part of it has to be known, so "Fix the login and add tests" stays. A word such as review, security, crash or design keeps the model, and so does an order that tells a search to change something.
- **It stays** when the call names a model, when the definition of the type fixes one, for a type that is not found (those of plugins), for a fork, and with `CLAUDE_CODE_SUBAGENT_MODEL`.
- **The model of now** is read from the answer that has the call. Claude Code writes it about 50 ms after the hook begins, so the hook looks for it for at most 0.5 s. Without a known model it stays.
- **What is counted** is in `model-table.jsonl` beside the settings of the person: time, id of the call, kind, the two models, and whether it was changed. The page Spending joins it with the files of the agents by that id, and says what the same tokens cost with the other model. A smaller model can need more of them.

It costs no token in "only count", and about 0.1 s for each start of an agent: 40 ms of its own and the wait for the answer. "On" adds the check of auto mode from the table above. If the hook fails or takes 3 s, the agent starts as it was asked.

Tried with Claude Code 2.1.358 in two short runs, in auto mode and in the mode that asks, position "on": a search and an `Explore` began with Haiku, a call that named Sonnet and a task in doubt stayed. By its words, 23 of 162 agents without a model on the computer of the author would have been given a smaller one.

### When the result is poor

The work goes up one step when the program sees it, and not when a model is unhappy with itself:

- the tests or the checks of the task fail after the agent said it was done, twice;
- the same work came back to the agent a third time;
- the agent reached its limit of turns, or said that it could not.

It begins again with the stronger model, with the brief, the changes made and the error. Not with the old conversation, which is the expensive part. One step for each task, and then the person is asked.

## What is measured

Not built, except the counts of the table above. The host writes one line for each agent and each turn in `services/work.jsonl`: day, project, kind, model, effort, the four counts of tokens, requests, largest context, seconds, and how it ended: accepted, came back, went up, dropped. No text of the task.

| Number | Why |
|--------|-----|
| Cost of an **accepted** piece of work, by kind and model, in dollars of the price list | A cheap model that has to do it twice is not cheap |
| Share that came back or went up | The quality |
| Share of the spending over 200 thousand of context | Lever 1 |
| Percent of the limit of the account used in a day, by tokens | The real thing, because the weights of the plan are not known |

A line of the table stays on the cheaper model when, after 20 pieces of work, an accepted one costs less and no more than 10% more of them came back than before. If not, the page says so and offers to go back. The page **Spending** shows the 7 days before and the 7 days of now, side by side.

## Limits

- The week before and the week after are not the same work. The comparison is by kind, and it is an indication.
- "Accepted" is guessed: the work was not sent back and the checks passed. The person can correct it.
- Instructions of a project that name a model for each work, such as those of the rulebook, win, because the conversation then names the model in the call, and the table leaves such a call as it is.

## Done when

- [ ] An agent of a test that waits 6 minutes for a command keeps its cache.
- [ ] What is written again after a lost cache is under 4% of the spending in a day of work, from 16%.
- [ ] The page shows the last 7 days by model, kind and size of the context.
- [ ] A week with "only count" says how much the table would have changed.
- [ ] With the table on, a test agent that fails twice begins again with the stronger model.
- [x] A conversation compacts at the size of the setting and goes on by itself with its open requests. The size and the going on were seen with the real program against a server of a script. The tests of the editor hold the setting, the open requests, and the work that goes on in one turn.
