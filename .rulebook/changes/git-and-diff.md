---
type: added
---
- **Git diff, gutter marks, branches, and history:** click any changed file in Source Control to open a Side-by-Side or Inline diff tab with file history, see added/modified/deleted line marks in the code editor gutter, create or switch branches, pull from upstream, and browse repository commit history.
- **A pull never holds the editor:** it can be stopped while the commits come, and one that takes longer than the setting "Longest pull" (10 minutes) is ended. Stage and commit work meanwhile.
- **Marks beside the lines tell the truth:** they follow each commit, and a file with tabs or a byte order mark shows only the lines that are different. Large files are compared without stopping the window.
- **Any name works in the history and the diff:** accents, brackets as in `[id].ts` and folders that begin with two dots. A merge lists what it brought, the history is new after a pull, and the files of an open commit always come.
- **The diff shows the file as it is now:** it follows each save, stage and commit, also beside the file that you edit, and compares a renamed file with its name before. The window goes on while a diff is made, and a file that has no lines to compare (binary, over 50 MB, a submodule) says so.
