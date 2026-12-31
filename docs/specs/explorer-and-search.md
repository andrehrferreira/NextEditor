# Explorer and search in files

Built: the tree, with new, rename, delete, copy, cut, paste, duplicate and drag, the search, and the replace in files.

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

## Search and replace in files

The arrow beside the search opens the field for the new text. Each result then shows the old text struck out and the new one after it, and nothing changes before a button is pressed: on a place, on a file, or **Replace All**, which asks first with the numbers of places and files.

- Every match of a line is a result. What `.gitignore` names is left out. Text that is not saved is searched as it is on the screen.
- A file with a tab gets the change in its editor, as one step of undo, and is saved. When it had unsaved text it stays unsaved, and the file on the disk stays as it was.
- A file without a tab is changed on the disk. There is no undo for it, and the question says so.
- All the other bytes stay: the mark at the start, tabs and ends of line, also when a file mixes them.
- A line that is not as the list shows it stays as it is, and so does a file that is not UTF-8. Output says which and why.
- With a regular expression, `$1` is a group and `$&` all that was found. Otherwise the new text is taken as it is.
- `src/ui/find_text.*` finds and changes texts, `src/ui/replace_work.*` does the work in parts of 8 ms per frame, also while the side bar shows something else.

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
- The search lists 5,000 places at most, and leaves out files over 5 MB and lines over 10,000 bytes. Replace All changes what is listed and says when there is more.
- A regular expression looks at one line at a time and counts bytes, so `.{3}` is not three letters when one of them has an accent.
- After an undo of a replace, saving writes spaces for the tabs that were inside of a changed line, as for any line that is edited.

It costs no tokens: nothing here writes to a conversation.
