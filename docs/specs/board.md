# Board

A tab with the work in progress, what waits for the person and what comes next, for all conversations of the window. Command **Board**, or its icon in the activity bar, whose number says how many things wait.

## What is on it

From the top:

| Part | From |
|------|------|
| Buttons | A mod, with `editor.command(id, title, run, board=True)` |
| The first line | The editor counts: rows of work, things that wait, the queue |
| Waiting for you | A conversation, with the tool `board`: text, detail, ready answers and something to look at |
| Work in progress | A conversation and the editor, see below |
| Queue and lines | A conversation, with the same tool |

## The work in progress

Each row has a title that a person understands, and under it one line with what it does now.

| Row | Shown |
|-----|-------|
| `work` with an `agent` | While that agent, or that command in the background, works. An agent that waits for its own job works too. Its technical name and its last step are in the tooltip |
| `work` without an `agent` | Until the conversation takes it away. For what the editor cannot see, such as a print |
| An agent that no `work` names | While it works: what it is for, and its last step. It costs no tokens |
| A command in the background that no `work` names | While it works. One of an agent on the board is not shown again |
| The conversation itself | While it asks something, or works and has no `work` without an agent |

An agent has a face, and other work has a dot. With several conversations each one is the heading of its work.

The board opens by itself once in each folder, the first time that something waits, and never while a field has the keyboard.

## The tool

`board(work, waiting, queue, lines)`. A list that is given takes the place of the one before of the same conversation, and the others stay. The same question again keeps its answer. Another text, detail or option with the same `id` asks afresh. When nothing that works has the name in `agent`, the tool says after `ok` that the row is hidden until then. **Remove** on an item takes it away for good: the conversation gets no message (no tokens), and the same id and text in a later list is left out.

It runs without a question to the person, because it changes only what the board shows. Only a conversation of the window can use it, so that the answer finds its way back.

## An answer

1. The person clicks a ready answer, or writes one and sends it.
2. It goes out 4 seconds after the last one, together with the others of that conversation, in one message in the name of the person: `My answers on the board:` and a line for each. A click on an answer changes it: before it went out nothing else is sent, and after that the new one goes too.
3. A conversation at work reads it without a new turn. One that asks something, or cannot take a message now, gets it later.

## Only the person answers

| Who tries | What happens |
|-----------|--------------|
| A tool | None has a way to give an answer. A field `answer` in `waiting` is ignored |
| `window_input`, from a conversation, a script or a mod | Refused, with the reason |
| A click while an agent uses the mouse or the keys of the window | Nothing is answered, and the log says why |
| An editor driven by `--step` with the accounts of the person | The same |
| A click less than half a second after the item came | Nothing. It was for what was there before |

The file of the board is not protected against a program that writes into the data of the editor, as its settings and sessions are not.

## Where it is kept

`boards/<file of the session>` in the data of the editor, never in the folder of the project: the work, what waits, what was typed, what was answered and whether it went out. After a restart all of it is there, and an answer that did not go out goes then.

## What it costs

| What | Cost |
|------|------|
| The tool in the list of a conversation | 1,467 bytes, about 370 tokens (1,112 before it had `work`). Also while the setting is off, because the list of tools does not follow it |
| A call | What it gives, and `ok`. None is needed when an agent ends, because its row goes away by itself |
| Answers of the same moment | One message, so one wake of a conversation that rests |
| Waiting for an answer | Nothing: no program and no request waits |
| Nothing changed | Nothing is sent |

**Settings > Agent > Board** (`agent.board`) turns it off: no icon, no command, and the tool says that the person turned it off.
