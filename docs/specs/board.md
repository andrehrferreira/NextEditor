# Board

A tab with what waits for the person, the agents at work and what comes next, for all conversations of the window. Command **Board**, or its icon in the activity bar, whose number says how many things wait.

## What is on it

| Part | From |
|------|------|
| Waiting for you | A conversation, with the tool `board`: text, detail, ready answers and something to look at |
| Agents | The editor, from the conversations of the window. It costs no tokens |
| Queue and lines | A conversation, with the same tool |
| Buttons | A mod, with `editor.command(id, title, run, board=True)` |

The board opens by itself once in each folder, the first time that something waits, and never while a field has the keyboard.

## The tool

`board(waiting, queue, lines)`. A list that is given takes the place of the one before of the same conversation, and the others stay. The same question again keeps its answer. Another text, detail or option with the same `id` asks afresh.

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

`boards/<file of the session>` in the data of the editor, never in the folder of the project: what waits, what was typed, what was answered and whether it went out. After a restart all of it is there, and an answer that did not go out goes then.

## What it costs

| What | Cost |
|------|------|
| The tool in the list of a conversation | 1,112 bytes, about 280 tokens. Also while the setting is off, because the list of tools does not follow it |
| A call | What it gives, and `ok` |
| Answers of the same moment | One message, so one wake of a conversation that rests |
| Waiting for an answer | Nothing: no program and no request waits |
| Nothing changed | Nothing is sent |

**Settings > Agent > Board** (`agent.board`) turns it off: no icon, no command, and the tool says that the person turned it off.
