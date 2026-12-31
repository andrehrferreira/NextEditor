# Find, cursors, lines, brackets, guides, folding, spaces and first lines

## Goal

Changing a text needs no other program: what VS Code does with Find and with whole lines works here, with the same keys.

## Find and replace in a file

| Keys | Does |
|------|------|
| `Ctrl+F`, `Ctrl+H` | Open the box, without or with the field for the new text. A word that is selected goes into it |
| `Enter`, `Shift+Enter`, `F3`, `Shift+F3` | The next match and the one before it, around the ends of the file |
| `Alt+C`, `Alt+W`, `Alt+R` | Match case, match whole word, use a regular expression |
| `Alt+L` | Find in the selection: only the part that is selected now is looked at. The part grows and shrinks with its text |
| `Enter` in the field for the new text | Replaces this match and goes to the next one |
| `Escape` | Closes the box |

- **The new text** takes `$1` and `$&` from a regular expression. Without one, every sign is only itself.
- **Replace All is one step of undo.**
- **The window never waits for a search.** It runs beside the window, and the box says `Searching...`. An expression that is wrong or takes too long is told in the box.
- **A narrow box** has the options, the count and the arrows under the field, in as many lines as they need. The count is left out where it has no room.

## Several cursors

What a key, a letter or a command for lines does happens at every cursor, as one step of undo.

| Keys | Does |
|---|---|
| `Alt+Click` | One more cursor there, or one less when there is one. Dragging, or a double click, selects with the new one |
| `Shift+Alt+Drag`, `Shift+Alt+Click` | A column: a selection in each row from the cursor to the mouse. Rows that end before the column are left out |
| `Ctrl+Alt+Up`, `Ctrl+Alt+Down` | One more for each, a row higher or lower |
| `Ctrl+D` | Selects the word, and then the next place with the same text |
| `Ctrl+Shift+L` | Selects all these places, 10 thousand at most, and says so when there are more |
| `Escape` | Back to the first one |

- **Capital letters:** from a cursor alone, `Ctrl+D` and `Ctrl+Shift+L` look for the whole word with the same capital letters. From a selection they look for the text in any letters, unless "Match Case" of Find is on.
- **Copy and paste:** a copy has the selections one in each line. A text with as many lines as there are cursors gives one line to each.
- A bracket is closed, or put around the selection, only when that is right at every cursor.
- The screen goes to the cursor that was added last. While one of them is on the screen, typing does not move it.
- Find, Go to Line and a click leave one cursor. The session keeps the first one, and what goes to a conversation is the selection of the first.
- `TextBuffer::ForEach` does something at each cursor, and `CodeView` draws all of them.

## Commands for lines

They work on the lines of the selection, or on the one of the cursor. All are in the command palette, and each is one step of undo.

| Command | Keys |
|---------|------|
| Copy Line Up, Copy Line Down | `Shift+Alt+Up`, `Shift+Alt+Down` |
| Move Line Up, Move Line Down | `Alt+Up`, `Alt+Down` |
| Toggle Line Comment | `Ctrl+/` |
| Join Lines | None. A line alone takes the one below it |
| Sort Lines Ascending, Sort Lines Descending | None. By the alphabet of the person. Without a selection, the whole text |

- **The keys count only while the text has the keyboard.** In the terminal, in the message of a conversation and in Find they are not commands. Others are chosen in the settings, as for every command.
- A line where the selection ends before its first letter does not count.
- A language without a comment for one line has no Toggle Line Comment.

## Brackets and quotes

- **What closes a bracket or quote is put in with it**, before a space, the end of the line or one of `;:.,=}])>`. A quote only where the language has a text in it: not in a comment, in a text or after a letter (`don't`), but after a prefix such as `f`. Plain text and Markdown close only brackets. Three quotes are closed by three where the language has them.
- **Typing the closing sign goes over the one that was put in**, and Backspace between the two takes both. Only until the cursor leaves them.
- **A selection is surrounded** and stays selected. One of only spaces is replaced.
- **Enter between two brackets** puts the second in a line of its own.
- Off with `code.auto-close`.

**The bracket at each cursor and its pair are marked.** The pair is looked for when the text or a cursor changes, in 4 million letters at most, so that a bracket without one does not read a very large file.

`ClosingOf` in `src/code/syntax.cpp` decides, and `TextBuffer` keeps the pairs that were put in.

## Guides of the indent

One line for each step of the indent, through empty lines too. The one of the block that the cursor is in, opens or closes is lighter. Off with `code.indent-guides`. `src/code/blocks.cpp` finds them, up to 10 thousand lines from the cursor.

## Folding

A closed block leaves its first line, with the count of the lines that are hidden, and the line with the closing bracket.

| Command | Keys | What it does |
|---|---|---|
| `edit.fold` | Ctrl+Shift+[ | Closes the smallest open block around the cursor |
| `edit.unfold` | Ctrl+Shift+] | Opens the closed block of the cursor |
| `edit.fold-all` | Ctrl+K Ctrl+0 | Closes all |
| `edit.unfold-all` | Ctrl+K Ctrl+J | Opens all |

- The arrow beside the number does the same, and so does the count. Open arrows show only while the mouse is over the numbers. A click on the number of a closed block selects all of it.
- Python, YAML, Markdown, HTML, shell, SQL and plain text fold by the indent (`Language::foldsByIndent`), the others between two brackets that are not in a text or comment.
- One rule opens for all: a block that hides the cursor opens. So Find, Go to Line, a problem, an undo or a key need nothing of their own.
- `Folds` (`src/code/blocks.h`) is the only place that knows which row of the screen a line has. The place that is kept for the session and the preview of Markdown stay in lines of the text.
- Up to 500 lines the blocks are found in the frame. A longer text is read in another thread, 0.3 s after the last change (about 45 ms for 120 thousand lines), and what is closed follows the changes until then.
- Closed blocks are not kept when the file or the editor closes.

## Spaces and tabs

A dot for each space and an arrow for each tab: in the selection, always or never, with `code.whitespace`. The text in memory has spaces in the place of tabs, so `TabbedLines` (`src/code/text_buffer.h`) says where the file has them, with the rule that saving uses. It is read in another thread, and only for a file with tabs.

## First lines that stay at the top

The first lines of the blocks that the top of the screen is in stay there, from the outside in, and the end of a block pushes its line out. Off with `code.sticky-scroll`.

- Five at most, and never more than a quarter of the height: large letters leave less room.
- A click goes to the line. Of a bracket that stands alone, the line above it is shown.
- The cursor is never left under them when a key, Find or Go to Line moves it. The wheel can take it there.
- `Folds::Leads` finds them, with the blocks of folding. A closed block has none.

## Long lines that go on in the next row

Off at first, as in VS Code. Alt+Z, `view.word-wrap` in the palette or the setting `code.word-wrap` turns it on for all files. The command writes in the settings of the person, or of the folder when the folder has its own.

- A line breaks after a space or a sign, before what opens something, and inside a word only when the word is longer than a row (`BreaksOf` in `src/code/blocks.h`). The rows after the first one begin under the text of the line, or in the middle of the window when it begins further to the right.
- Up and Down go by rows and by columns of the screen, and go back to their column after a shorter row. With wrap off they go by lines, as before.
- Home and End go to the side of the row, and pressed again to the one of the line. The end of a row and the start of the next one are the same place in the text: `Caret::isAtRowEnd` says that the cursor is drawn at the end.
- The number and the arrow of a block are at the first row. The mark of git and the line under a problem go along all rows. The message of a problem is after the last row, and can run out of the window.
- The top of the screen stays at the same line when wrapping changes, and is kept for the session in lines of the text, with a part of one.
- `Folds` knows the rows, as it does for closed blocks. With wrap off none of it runs.
- All lines are wrapped again when the width or the size of the letters changes. When that took more than 4 ms, the next time waits until the width has rested for 0.15 s: about 20 ms for 100 thousand lines of three rows. A change of the text wraps only its own lines.

## Large files

A file up to 50 MB opens (`kLargestFile` in `src/code/editor_code.cpp`).

**A text that is not saved comes back after a crash.** The session, which another start reads, has the text of each tab that is not saved, and gets it about once per second. A text over 1 MB has a file of its own beside the session, because to write it again with the session each second froze the window for more than a second (`src/app/large_texts.h`):

- The copy begins when the person rests for 0.3 s, or after 10 s without a rest. It takes 3 ms of each frame, and another thread writes it. The session names it within a second after that. So a crash loses what was written since the last rest and in about the two seconds before it, for 20 MB, and more only when the person does not rest for 10 s.
- Each copy is a new file. The session goes on naming the older one until the new one is whole, and only then the older one goes away. The file of a text that was saved or closed goes away too.
- When a file cannot be written, as on a full disk, the older copy stays, the log says why, and the window tries again every 5 s. A window that closes then asks first.
- Closing the window writes at once what is missing.
- An editor from before this (1 MB and more was in the session too) does not know these files. It opens the tab with the text that is saved and says nothing. The text that was not saved stays in `sessions/<folder>-<number>.<process>-<birth>-<number>.text` of the store, as plain text. A file that this window did not know goes away only after 14 days.

### How long it takes

The longest frame in ms, and the seconds of the whole step, in C++ files of 20 MB (279 thousand lines) and 49 MB (684 thousand lines). Before is the editor of before the files for unsaved texts, after is the one with them. Each was run three times with a hidden window and the best run is here for each number, because other builds and editors ran on the same computer. The computer was busier for the numbers of before, so small differences between the columns prove nothing. The large one is the rest with an unsaved text, where the window stopped again each second.

| Step | 20 MB before | 20 MB after | 49 MB after |
|---|---|---|---|
| Open | 422 (0.6 s) | 252 (0.4 s) | 908 (1.1 s) |
| Type ten letters | 14 (0.2 s) | 9 (0.2 s) | 9 (0.2 s) |
| Rest with an unsaved text | 1134 (8.8 s) | 254 (2.5 s) | 693 (4.4 s) |
| Find a word that is there once | 93 (0.2 s) | 73 (0.2 s) | 110 (0.3 s) |
| Find a word that is there very often | 568 (4.2 s) | 221 (1.1 s) | 159 (1.7 s) |
| Save | 363 (0.7 s) | 280 (0.6 s) | 823 (1.6 s) |

- At 20 MB no frame was over 0.41 s after, in the best and in the middle one of the three runs. The slowest run is not in the numbers.
- **Known limit: at 49 MB, close to the largest file that opens, the window stops for 0.9 to 1.6 s when the file opens and for 0.8 to 1.3 s when it is saved.** These are the best and middle runs of two measurements, the second on a busier computer. The rest after a change stops it for 0.7 to 1.0 s. Typing stays at 9 ms in the best run and 70 in the middle one.
- Before, 49 MB has no best run: the two runs that were tried did not end in 170 s, and one frame at the rest after a change took 10.6 s in one of them.
- The rest includes waits of the measurement itself, so its seconds do not go to zero.

## Names of the settings

Decided: the settings keep the names of this editor, `code.*`, and the import from VS Code translates the ones of VS Code. The reasons:

- Every page of the settings has its own names in the same way (`appearance.text-size`, `terminal.kept-lines`), and all came in one change (`cbb2bdd`) with the import from VS Code, `src/settings/vscode_import.cpp`, which translates.
- Some have another unit: `code.line-height` is a percentage of the text, and `editor.lineHeight` is pixels or a multiple.

| Here | In VS Code |
|---|---|
| `code.text-size`, `code.line-height`, `code.indent`, `code.minimap`, `code.suggestions` | `editor.fontSize`, `editor.lineHeight`, `editor.tabSize`, `editor.minimap.enabled`, `editor.quickSuggestions`. These are imported |
| `code.indent-guides`, `code.word-wrap`, `code.sticky-scroll`, `code.whitespace`, `code.auto-close` | `editor.guides.indentation`, `editor.wordWrap`, `editor.stickyScroll.enabled`, `editor.renderWhitespace`, `editor.autoClosingBrackets`. These are not imported |
| `code.check`, `code.check-delay` | None |

## Checks

`tests/test_code.py` checks the text without a window: `CursorTest`, `CaretTest`, `PairTest`, `GuideTest`, `FoldTest`, `LineTest`, `FindInTextTest`, `TextTest`. `tests/test_workbench.py` does it as a person does: `FindInFileTest`, `LineCommandTest`, `CaretTest`, `PairTest`, `FoldTest`, `LeadTest`, `SpaceTest`, `WrapTest`. `tests/test_session.py` ends the editor in the middle of a copy and refuses its files: `LargeTextTest`.
