# A tab in a window of its own (phase 3 of 01-plan.md)

The owner asked for several windows "igual o vscode": three chats at once, or a file and two chats, also on another screen.

## Decision: a second window of the same process

One `App`, one list of documents. A new window is a second tree of groups, drawn by the same code. ImGui multi-viewport, which the
host has on already, makes the window of Windows and its swap chain.

| | (a) same process | (b) another process takes the tab over |
|---|---|---|
| Text not saved, and its undo | The editor object does not move. Nothing is lost | The text goes through the session. The undo is lost |
| Conversation at work | The tab changes its group number. Claude does not notice, 0 tokens | The link has to change hands. An error there means `--resume`, which pays for the whole context again |
| Operations of the MCP server | One window for a folder stays true, no change | `windows`, `send_message` and `documents` have two answers for a folder |
| `app.restart` | One session file has all the windows | Two processes write the same file and close in step |
| A crash | Closes all windows, and all come back from the session, as today | Closes only one |
| Memory | A swap chain for each window | A whole editor for each window: fonts, git, plugins, host |
| Code | The trees, the drawing of a window, the session | The hand-over of files, conversations, terminals and panels |

(b) is better only at a crash, and the session covers that. (a) is less code and loses nothing.

## What the person sees and does

- Menu of a tab, and the palette: **Move into New Window**. The tab goes to a window with the title bar of Windows, so
  minimize, maximize, snap, Alt+Tab and the task bar work. That window has tabs, groups and splits, and no side bar or panel.
- **Drag a tab out of the window** and let it go: the new window opens there. A drop on something of the editor that takes no
  tab does nothing, as before.
- **Drag back**: a drop on the tabs or on an edge of any window moves it there. **Move into Main Window** does it without the
  mouse. A window whose last tab leaves goes away.
- **Closing that window**, as in VS Code: its tabs close. What would lose something goes to the main window instead: a file that is not saved,
  and a conversation that works, asks, or has a command in the background. A conversation that closes stays in the list.
- **Closing the main window** closes all. The next start brings each window back with its tabs, place and size.
- What opens goes to the window that the person works in. The palette and the question about unsaved work show over that window.
- With the main window minimized the others go on.

## Structure

- `App::windows`: for each one its number, `GroupNode groups`, place, and whether it is maximized. `App::groups` stays the tree of the main
  window. Group numbers are unique over all trees, so `Document::group` still says all.
- `App::NodeOf(group)` and `App::TreeOf(group)` look in all trees, in the place of `FindGroup(groups, ...)`.
- The main window always keeps a group, and shows the start page when it is empty.
- Session: `windows: [{groups, place, maximized}]` beside `groups`. An older editor ignores it and puts those tabs in its first group.
- Hidden checks draw the window inside of the main one. `--windows` gives them real windows that are never shown.

## Parts

1. Model, menu, commands, drawing, closing, session.
2. Drag out and back, between windows.
3. Later: `screenshot` and `window` of the MCP server for the other windows; files dropped from the Explorer on them; their own scale on a
   screen with another DPI; the rare questions (keys, SSH, plugins) over the window in front.
