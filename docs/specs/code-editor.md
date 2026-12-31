# Find, lines, brackets, guides, folding, spaces and first lines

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
- Home and End go to the side of the row, and pressed again to the one of the line. The end of a row and the start of the next one are the same place in the text: `CodeView::m_rowEnd` says that the cursor is drawn at the end.
- The number and the arrow of a block are at the first row. The mark of git and the line under a problem go along all rows. The message of a problem is after the last row, and can run out of the window.
- The top of the screen stays at the same line when wrapping changes, and is kept for the session in lines of the text, with a part of one.
- `Folds` knows the rows, as it does for closed blocks. With wrap off none of it runs.
- All lines are wrapped again when the width or the size of the letters changes. When that took more than 4 ms, the next time waits until the width has rested for 0.15 s: about 20 ms for 100 thousand lines of three rows. A change of the text wraps only its own lines.

## Checks

`tests/test_code.py` checks the text without a window: `CursorTest`, `PairTest`, `GuideTest`, `FoldTest`, `LineTest`, `FindInTextTest`, `TextTest`. `tests/test_workbench.py` does it as a person does: `FindInFileTest`, `LineCommandTest`, `PairTest`, `FoldTest`, `LeadTest`, `SpaceTest`, `WrapTest`.
