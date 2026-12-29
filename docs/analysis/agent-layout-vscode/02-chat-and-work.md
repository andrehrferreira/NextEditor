# 02 — Chat and work apart (r7, r18, r19, r21)

The owner's words: "I say one thing, you do 300 things in parallel and I don't see the answer, so let's split this screen
into a chat where you only answer what I ask, and a sidebar at the right with the timeline of what is being done in your
session". This goes before parity with VS Code wherever the two disagree. The extension has nothing like it: everything
sits in one column, and only "Focus view" folds the tools into summary rows (see 01).

## What the panel does now

| Part | Before | Now |
|---|---|---|
| Chat column | messages, answers, thoughts, every tool card and its output, mixed | only what the person and Claude say: messages, answers, `/` command answers, notices, errors, and the plan of ExitPlanMode (an answer to approve) |
| Tools, thoughts, subagent steps | in the chat | in the **work**: a timeline of the steps, with the person's messages as one-line turn titles |
| Running agents | card over the message box | wide panel: top part of the work column (50% by default, the line between the parts can be dragged); narrow panel: stays over the message box |
| Todos | card over the message box | wide panel: in the work column, over the steps; narrow panel: over the message box |
| Pictures | only inside the tool card that made them | also in the chat, under the answer: files of pictures that the answer names (link, code or plain path that exists), and the last 3 pictures that tools returned since the answer before; click opens it whole |
| Colours | Claude orange (217,119,87) on the spinner, "Working..." text, waiting dot, send button, question edge | logo colours from icon.png pixels: `brand::kCyan` (2,178,251), `brand::kBlue` (31,81,251), `brand::kViolet` (135,34,251) in `src/ui/theme.h` |

## Messages that the person did not write (r33)

Claude Code sends some things as messages of "user" that nobody typed. In the transcript they have `origin.kind` `peer`
(another session, `isMeta: true`) or `task-notification`; live they can come with neither, so the text decides too. These
become a `Relayed` entry in the work, one line "<sender>  <headline>" that opens the whole text:

| Comes as | Sender shown |
|---|---|
| `Another Claude session sent a message:` / `<agent-message from="X">` / `<cross-session-message` / `[Subagent hand-back]`, or `origin.kind: peer` | X, or `origin.from`, or "Another session" |
| `<task-notification>` or `origin.kind: task-notification` | "Task", with its `<summary>` as the headline |
| `[SYSTEM NOTIFICATION` | "Claude Code" |
| a message that is only a `<system-reminder>` (the editor's note about agents that ended with the process) | "Notice" |

`kGoOn` and `kAfterRestart` stay hidden as before, and a person's own message keeps a reminder around it out of sight.

## Header (r28)

The conversation tabs moved to the workbench (workbench-groups). The header now has the title of the conversation
(double click renames it) and four buttons: work, history, new, "...". The buttons and menu item that moved the panel
to the middle or hid it, and `/window` (`ChatCommand::Center`), are gone.

Since 2026-12-28 there is no header: its title was the one of the tab again. The buttons of the conversation in front are
in the row of the tabs of its group, then the account with its used percent, small and grey, then the button that splits.
A double click on the tab renames. Without room, the buttons go into "..." first, then only the icon of the account stays,
and in a very narrow group the account is in the menu too (`AssistantView::FitTop`, `DrawTop`).

## Layout

- **Wide panel** (from 760 px, the usual case now that the middle of the window goes away with no document open): the
  chat in the middle, the work in a column at the right (38% of the panel, 300 to 560 px). The column has the title
  "Work" with the working time and an X that hides it.
- **Narrow panel** (the side panel of 480 px): the chat alone. The button "Show the work" (activity icon) puts
  the work in place of the chat; the message box stays under it.

## Links between the two

- Under each message of the person in the chat: "N steps of work". A click scrolls the work to that turn (in a narrow
  panel it opens the work first).
- Each turn title in the work ("Turn <message>"): a click goes back to that message in the chat.
- Assumption: the owner asked "click an answer and the timeline scrolls to its work". The link sits under the message
  instead, because a click on the answer's text is already a text selection.

## Files

- `src/agent/draw_entries.h/.cpp`: `EntryShow {All, Chat, Work}`, which entries each view shows, turn titles, the
  "steps of work" line, pictures under an answer.
- `src/agent/assistant_view.h/.cpp`: the two columns, the work column split, the header button, `"agentWork"` in the state
  (`column`, `page`, `hidden`), brand colours.
- `src/agent/pictures.h/.cpp`: `PictureShelf::GetFile`, a picture of a file read again when it changes.
- `src/agent/timeline.h/.cpp`: `ChatEntry::Drawn::pictures`, `Kind::Relayed` with `from`, and the sorting of what the
  person did not write.
- `src/agent/assistant.cpp`: only the name "relayed" in the list of kinds of the state (it is indexed by the kind).
- `src/agent/composer.h`: `ChatCommand::Center` removed.
- `tests/fake_claude.py`: step `relay <json>`.
- `src/agent/composer.cpp`, `src/agent/question_box.cpp`: brand colours only.
- `src/ui/theme.h`: the `brand` namespace, added only.
- `tests/test_agent.py`: `ChatAndWorkTest`.

## Open

- The column split position lives only while the editor runs (saving it would need the session file, which is not part
  of this work).
- "Focus view" now only changes the page of an agent's own conversation: the chat never has tools any more.
- The "In use" badge in `src/agent/accounts_page.cpp` keeps the orange: that file belongs to the accounts session.
- A path of a picture with spaces in it is not found in the text.
