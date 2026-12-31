# Tabs in windows of their own

## Goal

A file or a conversation can have a window beside the main one, also on another screen, and nothing that works there notices the move. It costs no tokens: the process of Claude stays the same one.

## What the person sees

| Where | What |
|-------|------|
| Menu of a tab, command palette | **Move into New Window** and **Move into Main Window** |
| A tab dragged out of the windows of the editor | A window opens where it was let go. Dragged onto the tabs or an edge of any window, it goes there |
| The new window | The title bar of Windows, tabs and groups. The side bar, the panel below and the status bar stay in the main window |
| Command palette | **Close Window with These Tabs**, the same as the button of the title bar |
| `Ctrl+1` to `Ctrl+3` | The first groups of all windows, those of the main one before the others. The window of that group comes to the front |

## Rules

- **One editor.** All windows belong to one process, with one list of what is open. The undo, the text that is not saved and a conversation at work stay as they are, and a file has one tab.
- **Closing a window closes its tabs.** What would lose something goes to the main window: a file that is not saved, and a conversation that works, asks, or has a command in the background. A conversation that closes stays in the list.
- **A window goes away with its last tab.** The main one stays, also with none.
- **Closing the main window closes all.** The next start brings each window back with its groups, tabs, place and size.
- **A window can be reached.** A part of its title bar stays on a screen. One whose screen is gone comes over the main window.
- **The keyboard goes with the window.** The one that the person goes to has the active group. What opens goes there, and the palette and the question about files that are not saved show there.
- **A minimized main window stops nothing** in the others.

## Limits

- `screenshot` shows only the main window, and `window` gives places counted from its corner.
- Files dropped from the Explorer of Windows open only on the main window.
- All windows have the size of text of the main one, also on a screen with another scale.
- The questions about keys, SSH and plugins show in the main window.
- An older editor puts the tabs of all windows in the main one.

Why one process and not two: [the analysis](../analysis/workbench-groups/02-tab-to-window.md).

## Checks

`GroupTest` in `tests/test_workbench.py`, `OwnWindowTest` in `tests/test_agent.py` and `PanelTest` in `tests/test_mods.py`. Without `--windows` a check draws these windows inside of the main one. With it they are windows of Windows that nobody sees, and the focus is one that the check keeps. So nothing here proves what Windows does with the keyboard, with snapping or with two screens: a person looks at that.
