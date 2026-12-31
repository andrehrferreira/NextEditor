# Language servers

A language server is a program that knows one language, such as `clangd` for C++. The editor gives it the open files, and it answers with errors, words that fit, and where a name is from. They talk in the Language Server Protocol, over the standard input and output of the server.

State: errors, completion, hover, signature, go to definition, references, rename and format are written, with a server of the tests (`tests/test_lsp.py`). No real server was tried yet. The checklist is `.rulebook/tasks/phase5_language-servers/tasks.md`.

## What a person sees

- **In the text:** a line under the exact letters of an error (red), a warning (gold) or a hint (blue). An error or warning also has its message after the line, as the check of Python has now. The mouse over the letters shows the message and who says it.
- **In the Problems tab:** the same, together with what the check of Python, plugins and mods find, by line. A click goes there. The status bar counts errors, and warnings when there are some.
- **Completion:** the list that opens while the person types has the words of the server first, and then the ones that the editor knows by itself. Enter or Tab takes one, with the line that includes its header when the server gives one, as one step of undo. Ctrl+Space asks at any place, and Escape closes the list and also stops an answer that did not come yet.
- **Signature:** after an opening bracket the function is over the line, with the parameter of now in blue.
- **Hover:** the mouse that rests 0.35 seconds over a word shows what the server says about it.
- **Go to Definition:** F12, or Ctrl and a click. It opens the file at the name, also one outside of the folder, such as a header of the compiler.
- **Find All References:** Shift+F12 lists the lines with the name, in the place of the files of the palette. Letters make the list shorter, and Enter goes there.
- **Rename Symbol:** F2 asks for the new name and then shows each file with the number of its places. Only the button after that changes something. The files open in tabs, each with one step of undo, and are not saved.
- **Format Document:** Shift+Alt+F, as one step of undo. It does nothing when the text changed before the answer came.
- **When a server does not run**, the Problems tab says why in one line: it is not installed, the folder is not trusted, or it ended and what it said last. For a folder without trust, a button asks the question.
- **Language Servers: Restart** in the command palette starts them again.

## When a server runs

All of these are needed:

1. The switch of language servers in the settings is on.
2. A file of its language is open, has its text on the screen of this window or had it, and is inside of the open folder.
3. The person trusts the folder: `Assistant::IsTrusted()`, the same yes that conversations use.
4. The program is on the computer. The editor looks in PATH and downloads nothing. The settings have one for each language, and the word `off` there means none for this language.

It ends when no file of its language was open for 30 seconds, when the switch goes off, and with the window.

## Safety

- A server reads what the project says, and some run programs that it names, so nothing starts before the yes of the person.
- **Which program it is comes only from the settings of the person** (`userOnly`), never from the ones of a folder, and `set_settings` refuses to change it for agents, mods and scripts.
- It runs in the folder of the person in Windows (`HomeOfUser`), so that a program in the project with the name of a usual one is not taken. The project goes in `rootUri`.
- It gets no right to change files: `workspace/applyEdit` is answered with no.
- **What it answers is data.** Control characters and signs that turn the direction of a text are taken out, so that nobody takes a word that looks like another one. A completion changes only the file that the person types in.
- **A rename is whole or not at all, and only in the folder.** It is refused when one of its files is outside of the folder after its links and "..", is in `.git`, is no text, or when it would create, move or delete a file. The text of each file is compared with the one that the server read right before the change, and with one difference nothing is changed. Nothing is written to the disk until the person saves, and saving asks when another program changed the file.
- **A definition opens only a file with the letter of a drive.** Opening one of another computer (`//computer/share`) would send the name and the password hash of the person there.
- A server and what it starts are in a job of Windows that ends with the window, however the window ends.

## Limits

| What | Limit | After it |
|---|---|---|
| File that is given to a server | 1 MB | The server does not get it |
| Problems of a file | 1000 | The rest is left out |
| One message | 32 MB | The server is ended |
| Text that is not a message, before one | 64 KB | The server is ended |
| Messages in 10 seconds | 50 000 | The server is ended: it says too much |
| Words of an answer | 2000, 50 in the list | The rest is left out, and the next letter asks again |
| Text of one completion | 10 000 bytes | The word is left out |
| Text of a hover, of a signature | 4000 and 2000 bytes | The hover is cut, the signature is left out |
| Files and places of a rename | 100 and 20 000, 1 MB for each file | Nothing is renamed |
| Answer to a question | 5 s, a definition, references, rename and format 15 s | It is taken back |
| Answer to `initialize` | 60 s | The server is ended |
| Answer to `shutdown` | 3 s | The server is ended |
| Falls | 4 in 3 minutes, with 1, 5 and 25 seconds before the next start | It stays off until the command or a change of the setting |

Only files that are open in the editor have problems. A server that tells about others is not heard.

## Decisions

- **Nothing waits in the thread of the window.** Looking for the program, starting it, reading, writing and making or reading JSON are in other threads. They sleep in Windows while nothing comes, so an idle server costs the editor no processor.
- **Positions are UTF-16**, the one unit that every server knows. A buffer counts bytes, so `src/lsp/protocol.*` translates with the text of the line.
- **A server gets the text as the buffer has it**, with spaces in the place of tabs. So its places are places of the buffer.
- **Each change sends the whole text**, 200 ms after the last key or at once before a question. With files up to 1 MB this is simpler than parts, and every server takes it.
- **An answer counts only for the text that it was asked about.** Each question has a number, a newer one of the same kind takes the older one back, and an answer after another change is dropped.
- **No snippets.** The editor tells the server so, and leaves out a word that is one anyway.
- **Its errors stay with their lines** while the person types: they move when lines come or go above them, until the server answers.
- **The check of Python in the editor stays.** Its error is left out when the server has one in the same line.
- **A server runs below the usual priority**, and so do its children, so that an index does not slow the typing.

## Cost

Off, the only cost is one look at a setting in each frame. No conversation gets anything of this by itself, so it costs no tokens. An agent that asks for the text of a file (`code`) gets its errors and warnings with it, at most 20 of them and then how many more there are.
