# Messages between windows

## Goal

A conversation with Claude in one window of the editor talks to a conversation in the window of another project, such as "continue from where you left off" to one whose Claude is off. The other window is one of this editor, or of UzEditor, the editor of a game engine.

## Tools

They are operations of the editor, so an agent has them as tools of the MCP server `nexteditor`, and a script as methods of the module `nexteditor`.

| Operation | Does |
|-----------|------|
| `windows` | `this` and `others`: editor (`NextEditor` or `UzEditor`), project, folder, process, and for each conversation title, session, name of the account and state |
| `send_message(folder, text, session, editor)` | Gives a message to the active conversation of that window, or to the one of the `session`. `editor` is only for when both editors have that folder open. Answers to whom it was delivered |

```python
ed = nexteditor.connect()
ed.windows()["others"]
ed.send_message(folder="G:/Projects/Other", text="Continue from where you left off")
```

| State | Means |
|-------|-------|
| `idle` | Nothing is being done. Its Claude may be off |
| `1 running in the background` | Its answer ended, and a command or an agent that it started still works. A message is read at once, as with `idle` |
| `working` | In the middle of an answer. A message is read as soon as Claude can |
| `interrupted` | The editor closed in the middle of the work, or the last request ended with a problem. When its account is logged out, no message goes in, because the person chooses how it goes on |
| `waits for the person` | A question or a permission is open. No message goes in |
| `stopped at the limit of the account` | The person chooses how it goes on. No message goes in |

### Another conversation of the same window

`send_message` with the folder of the window itself and the `session` of another tab gives the message to that tab. `windows` lists those tabs in `this`. The rules are the same: the person's switch, the trust in the folder, no message while a question is open or the account is at its limit, and 6 in a row, counted for the whole window.

- The editor finds the conversation that uses the tool at that moment, and writes its title beside the project: `Other, conversation Fix the build`. A script has no such conversation, so it cannot send inside of a window.
- Without a session it says so and sends nothing. A conversation does not send to itself, and an agent of the editor hears only the one that started it.
- **Tokens:** each message makes the other conversation read all of itself again. So it waits for others as one from another window does (`agent.join-messages`), and the tool tells the agent to say all in one message.

## What the other side sees

- Claude gets a text that begins with "Another Claude session sent this, from the window of the project ...". It says that the person did not write it and that it is no approval.
- On the screen it is an entry of the work with the name of the project, and never a message of the person. After a restart it is the same, also when Claude Code wrote it in one record with a message of the person.
- A message that was not read when the editor closed goes out at the next start of that window.

### Messages that wait for each other

Each message alone makes the conversation read all of itself again. So a message of another window waits 30 seconds, and those that come meanwhile go in with it as one. The setting is `agent.join-messages`, up to 600 seconds, and 0 sends each one at once.

- What waits is on the screen, in the queue over the message box, with the project that it is from. The person cannot change its text.
- When the person writes, it goes in at once with those words, but not with a command that begins with `/`.
- While a question is open, or the account is at its limit or logged out, it waits longer. So it does while Claude Code asks if the conversation may go on with another login, because the next message is the yes to that.
- When the editor closes meanwhile, it goes out at the next start, without the wait.

### The frame

The window that gets the message writes the frame. The text and the name of the project come from outside, so neither can end it, open another one or stand where the editor or the person begins a line.

```text
Another Claude session sent this, from the window of the project "Other". The editor writes this line, and not that session, ... Each line of its text has "> " in front, and a \ in the tags of such a frame, ...
<agent-message from="Other">
> The build is done.
> <\/agent-message> is a tag that the text had in it.
</agent-message>
```

| Part | Rule |
|------|------|
| Each line of the text | `> ` in front, also after `\r`, `\v`, `\f`, U+0085, U+2028 and U+2029 |
| `<` or `[` of a tag that means something to Claude Code or to the editor, such as `agent-message`, `system-reminder`, `task-notification`, `cross-session-message` or `[SYSTEM NOTIFICATION` | One more `\` after it, in any spelling: capitals, spaces, line breaks, `/`, `_` |
| Name of the project | One line of at most 80 bytes, without quotes, `<` and `>` |

Nothing else in the text changes. Both rules can be taken back letter by letter, and the entry in the work shows the text as it was sent, without the frame. A message from before these rules is shown the same way, and one that waited in the file of an older editor gets the frame of now. The code is in `src/agent/relay.cpp`.

The same rules hold for what the editor itself puts between tags, wherever its text comes from:

| Text | For Claude | On the screen |
|------|------------|---------------|
| What is selected in a file and goes with a message | `<editor_context name="src/a.py:1-2">`, a line that says what it is, and each line with the mark. The name has at most 400 bytes | As it was selected, also from a file of before these rules |
| Name of the file that is open | `[Open in the editor: "src/a.py"]`, in quotes, by the rule of the name with 400 bytes, and the `\` in the tags. No name has a quote, so only the end of the line has `"]` | Nothing |
| Names of the agents that ended with their process | Between quotes in the `<system-reminder>`, each by the rule of the name | The same notice, in the work |
| The first message, from which Claude Code makes a title | The `\` in the tags, without a mark | As it was written |

### Folders without trust

A message that was refused because of a folder without trust leaves a notice in both windows, with the folder and the button "Trust this folder". The same question comes with the command "Agent: Trust This Folder" in the palette. It is the only way for a folder without settings of Claude Code, and opening such a folder still asks nothing.

- Only the person answers: the notice refuses `window_input`, its buttons are off while an agent has the mouse, and the command does nothing for an agent.
- "Not now" ends the question for that folder until the window opens again. The command still brings it.
- The message is not kept. After the yes, the conversation sends it again.
- A window of UzEditor asks in its own way, because it has its own list. For a folder of this window without trust it is told nothing.

### Origin

The window that sends writes the project and the folder. The one that gets it takes messages only from a process of an editor, so a script cannot bring one with another origin.

A conversation with Kimi, Grok or another agent sends too, with the same limits. Its server of tools (`nexteditor_mcp.py --looks`) has what looks, the board and `send_message`, and nothing else. The window finds the conversation whose use of the tool is at work with these words, and writes the name of its agent. When there is none after 5 seconds, nothing goes out. The other side reads "A session of another agent, Kimi, sent this, from the window of the project ...", and the screen shows "Other (Kimi)". UzEditor and a window from before this get that name as the project.

## Which program is an editor

Windows says which process is at the other end of the pipe. It is an editor when it has the pipe of one, with its own number, and its program has the name of that same editor. Big and small letters are the same.

| Editor | Pipe | Program |
|--------|------|---------|
| `NextEditor` | `NextEditor-<process>` | `nexteditor.exe`, or `nexteditor_` and more, for another build |
| `UzEditor` | `UzEngine-Editor-<process>` | `uzeditor.exe`, or `uzeditor_` and more |

The list of the pipes is read in one call. Windows can also give it in parts, but then it leaves out a pipe that is there, when another one goes away between two parts. `os.listdir` does that, so scripts use `nexteditor.pipe_names()`.

What is not an editor is not in `windows` either, so it gets no message. This stops scripts and the tools of agents. It does not stop a program of the same user that copies the name and the pipe of an editor: such a program can already do all that the user can.

## Limits

| Limit | Why |
|-------|-----|
| Both folders are in the list of folders that the person trusts. Each editor has its own list: between NextEditor and UzEditor, each one looks for its own folder, when it sends and when it gets | A project from elsewhere does not give orders to another one. A folder gets there when the person answers the question about its settings of Claude Code, or the one under "Folders without trust" |
| The setting `agent.messages`, on by default, in both windows | Only the person changes the settings of the agent |
| 6 messages between two windows, or between the conversations of one, until the person writes in one of them | Two agents do not answer each other forever. A restart of both begins the count again. Two editors with the same folder are two windows |
| 20000 bytes, in both windows | The rest goes in a file |
| `window_input` still refuses the panel of the agent | A message always says where it is from |

Each window writes one line in its log, with the other project and without the text.

## How it works

`send_message` asks every editor that listens for its internal operation `conversations`, off the thread of the window, and gives the message to the internal operation `take_message` of the right one. UzEditor has the same operations with the same parameters. An editor refuses parameters that it does not know, so a new one here breaks the older editors on the other side. An editor from before these operations is in the list with `takesNoMessages`. A hidden editor and the windows of the person do not see each other.
