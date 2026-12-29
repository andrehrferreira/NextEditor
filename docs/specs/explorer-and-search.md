# Explorer and search in files

Built: the tree, with new, rename, delete, copy, cut, paste, duplicate and drag, and the search. Replace in many files is not built.

## Rules for files

1. Nothing that exists is written over without a yes. A name that exists asks: **Keep Both** ("notes copy.txt"), **Replace**, or **Cancel**. With more files to come it is **Skip**, and one answer can count for all of them.
2. What is replaced or deleted goes to the Recycle Bin. That is also so for the old one after a move from another disk, which is a copy.
3. A file with changes that are not saved is not replaced.
4. A move takes the tabs along, with the text that is not saved, and folders stay open in the tree under their new name.
5. A drag that moves asks first, because a drag can happen by accident and the explorer has no undo. With `Ctrl` it copies, and that asks nothing.
6. A folder does not go into itself. Links to other folders inside of it are not copied, and a notice says how many.

## How it works

`FileWork` (`src/ui/file_work.*`) does one job after the other. It belongs to the window and not to the tree, so a copy goes on while the side bar shows something else.

- A move on the same disk is one step of Windows (`MoveOnDisk`), which refuses a name that exists.
- A copy (`CopyOnDisk`) works on another thread, into `name.partN` beside its place. It gets its name when all of it is there, so a copy that fails or is stopped leaves nothing. If the editor itself ends in the middle, the `name.partN` stays.
- The clipboard has the format of the Explorer of Windows (`CF_HDROP` and `Preferred DropEffect`), so copy and cut work between both. What was cut is pasted once, and its rows are faint until then.
- Windows gives the clipboard to one program at a time. Each copy, cut and paste tries for 3 seconds on another thread and then says that it was not done. They go one after the other, and when one fails the ones after it are dropped, or a paste would bring what was there before. The files and if they were cut are read in one step (`TakeFiles`), so a paste never moves what was only copied.
- A hidden editor, as the tests use, has a clipboard of its own in the same format.

## Keyboard

A click on a file shows it and leaves the keyboard in the tree, or `Ctrl+C` would copy text and not the file. A double click goes on to write in it.

| Keys, in the tree | |
|---|---|
| `Ctrl+C`, `Ctrl+X`, `Ctrl+V` | Copy, cut, paste |
| `Shift+Alt+C` | Copy the path |
| `F2`, `Delete` | Rename, delete |

## Limits

- One row is selected at a time. Several files can be pasted from the Explorer of Windows, but not copied from the tree.
- The explorer has no undo.

It costs no tokens: nothing here writes to a conversation.
