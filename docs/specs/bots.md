# Bots: when something happens, tell an agent

Built: three occasions, two bots to begin with, the window of the command **Bots: Open** and of its icon at the bottom of the activity bar, limits and the list of what they did. Off by default: `bots.enabled`, which needs `host.enabled`. Each bot is off too until the person turns it on.

It is a part of the [host](nexthost.md), which knows every window and its events.

## Goal

The person writes down once what they would write each time: "review what you just did", "go on after that failure", "run the tests in the morning".

## A bot

| | |
|---|---|
| When | An agent finishes a turn of at least so many minutes, an agent fails, or a time of day, each day or Monday to Friday |
| Where | Any project, or one. In the conversation where it happened, or in a new one that knows nothing of it. A time always opens a new one |
| What | Words for the agent, up to 4,000 bytes |

**Reviewer** and **Try again** are there from the start.

## What a bot cannot do

- It only sends words. It answers no question and approves nothing, and the frame of its message says that to the agent ([relay.h](../../src/agent/relay.h)). What needs a yes waits for the person, also on the [phone](phone.md).
- Its words are those that the person wrote or read and saved. Nothing that came from outside, such as an answer, a log or an issue, is ever added to them.
- Only a press in the window adds, changes or turns on a bot, as with the [keys](ai-services.md). `set_settings` refuses `bots.*` to an agent. An agent that the person asked can write one with the tool `propose_bot`: the window opens with it, and nothing is kept until the person presses **Save**, which takes no press in its first second. It does not write over a bot that the person has open.

## When it stays quiet

- The conversation rests for 5 seconds first, so that the person can write. It waits up to an hour for agents and commands in the background, and for an open question.
- What the person stopped is no failure and no end.
- A turn that a bot began calls no bot that reviews, so two bots never answer each other.
- After a failure it tries twice in a row at most.
- All bots together send at most `bots.most` messages in an hour, 10 by default.
- At most one bot writes after one turn: the first in the list that fits.
- It does not write to an agent of the editor, which reports to who started it, and not to a conversation at the limit of its account.
- A bot with a time works only when its project is open then. The list says it when it was not.

**Stop all bots** ends all of it at once, also what waits.

## Cost

A message is one turn of the conversation: it reads all of it again, for 5% of its size in new input ([model by task](model-by-task.md)). **Reviewer** also starts one agent, and by default only after a turn of 2 minutes. That is why every bot is off at the start, and why the window says that it costs tokens. Not measured yet with real work.

## Files

| | |
|---|---|
| `src/nexthost/bots/` | `bots` is the part, `bot` what a bot is |
| `host/bots/bots.json` | The bots and the last 50 things that they did, without their words |
| `src/remote/bot_operations.cpp` | `take_bot`, how the words arrive in a window, which only the host asks for, and `propose_bot` |
| `src/bots_page/` | The window of the command |
| `tests/test_bots.py` | The checks |

The window tells in its report if a conversation `wasStopped`, `hasFailed`, `isOfBot` or `isAgent`.

## Still open

- Occasions from outside, such as a pull request or CI. Their text is not the word of the person, so the agent that reads it may change nothing.
- A bot that only tells the phone, when that has notices.
