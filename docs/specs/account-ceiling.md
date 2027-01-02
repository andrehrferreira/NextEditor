# Weekly limit of an account

## Goal

The person shares some accounts with others, so they say how much of the week the editor may use of each one. It holds for Claude, Codex, Kimi and Grok.

## Who sets it

Only the person, on the page of the accounts or with the button of the message in the conversation. No setting, tool or mod changes it, and the page does not take it from an agent that drives the window.

It is a percent of the week as the service counts it, so what others use counts too. 100 is no limit. A limit of 60% holds from 60% on, until the week ends, the person allows more, or a new reading says less. A week that counts only one model holds only that model back.

## What stops and when

| What | At the limit |
|------|--------------|
| Conversation, with its own agents, its title and what is handed over to it | Nothing new is sent, and the message waits. Work stops between two requests, or after 60 seconds when that does not come. Both go on by themselves |
| Question beside a conversation (`/btw`) | It is not sent, and the conversation says so |
| Supervisor | No new check or advice. One that runs goes to its end |
| Review of a pull request | It does not begin, and the page says until when. One that runs ends without a result. A merge goes on, because it asks no model |
| Talk of the assistant, typed or by voice | The sentence is not sent, and the bar says until when. An answer that runs goes to its end |

## What is not held

- Antigravity and OpenCode: the editor knows no week of them.
- Claude Code, Codex and the others in a terminal, or started by a command of an agent.
- Other programs and other computers with the same account, and a window of an older editor.

What these use counts from the next reading on. The AI services have their own limit, see [ai-services.md](ai-services.md).

## Another account

When the person allowed it to change by itself, the conversation goes on with an account of Claude that has room below its own limit. The one whose week ends first is taken, because what is left of that week is lost then. With the same day the one with the most room goes first.

## Reading the use

Looking costs no tokens: the editor asks the service, and no model. While something works with an account that has a limit, it looks every 5 minutes, every minute within 10 points of the limit, and every 30 seconds within 3. Codex, Kimi and Grok are also asked before a message when the last reading is old, for 10 seconds at most. When there is no answer the last reading counts.

## By how much it can go over

- What is used between two readings, also by others.
- The request that runs when the limit is reached.
- The talk of the assistant: what 5 minutes use, because its account is read at that pace.

An account whose use nobody could read yet is not held back, and the page says so.

## The file

`account-ceilings.json` in the folder of the settings has the limit and the last reading of each account, for all windows. It is plain text. A program with the rights of the person can write it, so it keeps the editor within the limit, and is no lock against a program that wants to get around it.
