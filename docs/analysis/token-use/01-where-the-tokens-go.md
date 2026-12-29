# Where the tokens go, and how to spend fewer

Measured on 2026-12-28 over the last 48 hours of all projects of one computer: 242 conversations, 21,000 requests. Only sizes were read, no text.

**Unit:** one token of new input of Opus 5.6. By the [price list](https://platform.claude.com/docs/en/about-claude/pricing), cache written for 5 minutes costs 1.25, for 1 hour 2, cache read 0.05, output 5. How the limit of a plan counts them is not public, so the shares are for comparing, not a bill.

## Result

| What was paid | Share |
|---|---|
| Cache written (new context, and context written again) | 46% |
| Cache read (the whole conversation, again at each request) | 32% |
| Output | 22% |

Agents take 68%, main conversations 32%.

**Thesis:** the waste is not in the answers that a person reads. It is in long conversations that are read again at each step, and in agents that wait until their cache is gone.

## Findings

1. **An agent that waits more than 5 minutes pays its whole context again.** Agents have a cache of 5 minutes, main conversations of 1 hour. It happened 409 times: 15.7% of everything, and 39% in the project whose agents wait in a queue for builds. Reading keeps the cache alive for 0.05, writing it again costs 1.25: 25 times more.
2. **Long conversations.** 48% was spent in requests with more than 200 thousand tokens of context. Each step there costs 10 to 15 thousand units before anything is written.
3. **Output: 98% of it is never read by a person.**

| Output | Share of the output |
|---|---|
| Thinking | 33% |
| Commands of Bash. In the project looked at closer, 84% of their text is scripts written inside of the call | 33% |
| Files written whole (Write) | 20% |
| Briefs, messages and reports between conversations | 8% |
| Final answers for the person | 1.6% |
| Text between the steps | under 1% |

4. **Reading files through Bash.** Results of Bash are 17% of everything, most of it `cat`, `sed` and `grep` (88% of these results in the project looked at closer); 70% of the text comes from results of more than 8,000 characters.
5. **A main conversation wakes for everything.** Notices of tasks, messages of agents and of windows, and hooks started 14% of all spending, and the person 12%. Each step after a notice costs about 20 thousand units, also when the answer is "noted".
6. **A tool that answers with its whole state.** One operation of the session journal gave about 10 thousand tokens at each call: 3% of a project. The same command of the shell, cut to 3 lines, costs nothing.

## Plan

Savings are calculated on the same data. They overlap, so they do not add up, and the second one leaves out what a new agent reads at its start.

| # | Change | Saves at most, all projects | In the project with the queue |
|---|---|---|---|
| 1 | No agent waits more than 4 minutes in one call: it looks again, which keeps the cache. The queue goes by order of arrival | 14% | 34% |
| 2 | Hand over at 150 thousand tokens: the agent writes its state in a file and a new one goes on | 15% | 22% |
| 3 | Files and searches in parts: names first, then only the lines needed. Scripts that are used again live in a file | not calculated | |
| 4 | Notices are put together. The main conversation answers only with a result, a decision or a problem | up to 14% | up to 8% |
| 5 | Less thinking and smaller models for simple work, such as tests and docs | up to 7% from thinking | 6% |

**Not a good general change:** a cache of 1 hour for agents (`CLAUDE_CODE_SUBAGENT_PROMPT_CACHE_TTL=1h`). It would save 29% where agents wait, and cost 3% more where they do not. Change 1 gets there without it.

## What the editor can do

- Show in Work the context of each agent and a mark at 150 thousand tokens, and offer the handover.
- Show when a cache is about to end, and how much was written again.
- Join the notices that come while a conversation works, and give them together.

## Checks

Measure again after a full day with the same meter. The plan works if the cache written again falls from 15.7% to under 4%, and the spending over 200 thousand tokens from 48% to under 20%, with no more work that comes back.

## Limits

- Sizes of single results are shared out by their number of characters, so they are estimates. The totals are what Claude Code wrote down.
- The two days had much 3D and test work, and may not be like others.
