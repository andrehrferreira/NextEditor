# The model for each task, and shorter conversations

Built: the levers for agents that wait (Lever 0), the text for the model, and the page Spending. The rest is not. The table and the measures are in the [host](nexthost.md), as a part of the [services](ai-services.md).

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
| Always | Shows the context beside the message box, and what the next step costs only for reading it |
| Above `agent.warn-at`, 150 thousand | One line: this is the moment to close the task and begin afresh |
| Above `agent.compact-at`, 200 thousand | Compacts, with the open requests and the decisions of the journal as what to keep. The editor gives the number to Claude Code as [`autoCompactWindow`](https://code.claude.com/docs/en/model-config) |
| The person comes back after the cache ended, with more than 100 thousand | Offers to begin afresh from the journal, because the next message pays for all of it as new. The cache of a main conversation lasts [1 hour in a plan](https://code.claude.com/docs/en/prompt-caching), and that of an agent 5 minutes |
| A task ends and another begins | Offers a new conversation with the summary of the journal |
| The output of a tool is longer than `agent.longest-output`, 12 thousand letters | Goes to a file, and the model gets the start, the end and the name of the file: a `PostToolUse` hook with [`updatedToolOutput`](https://code.claude.com/docs/en/hooks) |
| Messages of agents and of other windows arrive one after the other | They wait up to 60 s and go in together, because each one alone makes the model read everything again. What the person writes never waits |

What the editor tells the model, in its own text (`agent.save-tokens`, about 135 tokens in the cache of each request, so about 7 tokens of new input for each step; agents do not get it): answer the person with results, decisions and problems, and one line for a mere notice; read the lines that are needed and not the whole file; keep a script that runs twice in a file; give an agent the goal and the names of the files, not their content; an agent gives back under 200 words, and the rest in a file; wait for an event and do not ask "is it done".

Nothing is lost by a compaction that the journal has. What is not there can be, so it never happens in the middle of a task when it can wait for its end.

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

The editor applies it with a hook on the tool `Agent` that changes its `model` (`updatedInput`), or with [`agent.spawn`](https://code.claude.com/docs/en/plugins/mods/overview), which also sees an agent that comes back. Which of the two works in the way the editor runs Claude Code is **to be tried**.

Three positions of `agent.model-table`: **off**, **only count** (says what it would have chosen, changes nothing) and **on**. It begins with "only count" for a week.

### When the result is poor

The work goes up one step when the program sees it, and not when a model is unhappy with itself:

- the tests or the checks of the task fail after the agent said it was done, twice;
- the same work came back to the agent a third time;
- the agent reached its limit of turns, or said that it could not.

It begins again with the stronger model, with the brief, the changes made and the error. Not with the old conversation, which is the expensive part. One step for each task, and then the person is asked.

## What is measured

The host writes one line for each agent and each turn in `services/work.jsonl`: day, project, kind, model, effort, the four counts of tokens, requests, largest context, seconds, and how it ended: accepted, came back, went up, dropped. No text of the task.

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
- Instructions of a project that name a model for each work, such as those of the rulebook, are read as the start of the table, so that two rules do not fight.

## Done when

- [ ] An agent of a test that waits 6 minutes for a command keeps its cache.
- [ ] What is written again after a lost cache is under 4% of the spending in a day of work, from 16%.
- [ ] The page shows the last 7 days by model, kind and size of the context.
- [ ] A week with "only count" says how much the table would have changed.
- [ ] With the table on, a test agent that fails twice begins again with the stronger model.
- [ ] A conversation compacts at the size of the setting and goes on with its open requests.
