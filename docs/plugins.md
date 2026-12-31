# Write a plugin

A plugin adds commands and panels to NextEditor. It is a folder with a little Python, and you need no other tool. This guide makes one
from nothing. It takes about ten minutes.

You need Python 3.11 or newer on your computer.

## 1. Make it
1. Press `Ctrl+Shift+X`. The page *Plugins* opens.
2. Click **New plugin**, type `Hello` and press `Enter`.

The plugin runs at once, and its code opens. What you got is a folder with two files:

| File | What it is |
| --- | --- |
| `plugin.json` | The name of the plugin, and which file starts it |
| `main.py` | The code |

**For this folder** puts it in `.nexteditor/plugins/hello` of your project, so that other people of the project get it too. **For you**
keeps it on your computer, for every project.

The code that is there already counts lines and lists the TODOs of a file. Try it, then go on.

## 2. A command
Delete all of `main.py`, write this, and save with `Ctrl+S`:

```python
def say_hello():
    editor.log("Hello!")


editor.command(id="hello.say", title="Say hello", run=say_hello)
```

Press `Ctrl+Shift+P`, type `Say hello` and press `Enter`. The words are in the *Output*.

- `editor` is there from the start. You do not import it.
- Each time you save, the plugin starts again. You never restart the editor.
- The `id` is yours alone: begin it with the id of the plugin. A command whose id is taken is left out, and the Output says so.
- `print` writes to the Output too. `editor.warn` writes a warning. Do not use `input`: the editor talks to the plugin that way.

## 3. Change the open file
`editor.call` asks the editor for something. This command sorts the lines of the file in front:

```python
def sort_lines():
    for document in editor.call("documents"):
        if document.get("inFront"):
            path = document["path"]
            text = editor.call("code", path=path, to=1_000_000)["text"]
            lines = sorted(text.rstrip().splitlines())
            editor.call("change_code", path=path, text="\n".join(lines) + "\n", label="Sort the lines")


editor.command(id="hello.sort", title="Sort the lines", run=sort_lines)
```

The text comes with an empty line at its end, which `rstrip` takes off. `Ctrl+Z` takes the change back in one
step. The file is not saved until you save it.

What you will ask for most:

| Call | What it does |
| --- | --- |
| `editor.call("documents")` | The open tabs. The one with `inFront` is on the screen |
| `editor.call("files", search=".py")["files"]` | Files of the project |
| `editor.call("code", path="a.txt")["text"]` | The text, also what is not saved |
| `editor.call("change_code", path="a.txt", changes=[{"old": "red", "new": "blue"}])` | Puts one text in the place of another |
| `editor.call("open", path="a.txt", line=3)` | Shows a file at a line |
| `editor.call("command", id="edit.undo")` | Runs a command of the editor |

When the editor cannot do it, `editor.call` raises `nexteditor.EditorError`. Catch it if the plugin should go on:

```python
import nexteditor


def open_notes():
    try:
        editor.call("open", path="notes.txt")
    except nexteditor.EditorError as problem:
        editor.warn(f"No notes here: {problem}")


editor.command(id="hello.notes", title="Open my notes", run=open_notes)
```

## 4. A panel
A panel is a small window. Its function is called again about once a second, and each line in it adds a row:

```python
greeted = 0


def draw(ui):
    global greeted
    ui.text("Who says hello?")
    times = int(ui.slider("Times", 1, 1, 5))
    if ui.button("Say hello"):
        greeted += times
        editor.log("Hello! " * times)
    ui.value("Greeted", greeted)


editor.panel(title="Greetings", draw=draw)
```

Open it in the menu **Tools**, or in the page *Plugins*.

| Row | What it gives back |
| --- | --- |
| `ui.text("words")` | Nothing |
| `ui.value("name", 3)` | Nothing |
| `ui.button("name")` | `True` once, after a click |
| `ui.slider("name", first, smallest, largest)` | The number that was chosen |

The editor knows a slider by its place. So put sliders first, and rows that come and go under them.

## 5. Events and the status bar
The editor can tell a plugin what happens to the files, and a plugin has one text in the status bar. This one counts the words of a file
when you go to it and when you save it:

```python
def count(path):
    if not path or not path.endswith((".md", ".txt")):
        return editor.status("")
    text = editor.call("code", path=path, to=1_000_000)["text"]
    editor.status(f"{len(text.split())} words", detail=path)


editor.on("document", count)
editor.on("save", count)
```

It needs a permission, so write `"permissions": ["files"]` in `plugin.json`, as in part 9. The person sees what a plugin asks for before
it runs. Without the permission the plugin stops at the line with `editor.on`.

| Event | When | Permission |
| --- | --- | --- |
| `"open"` | A file was opened in a tab | `files` |
| `"close"` | Its tab was closed | `files` |
| `"save"` | It was saved in the editor | `files` |
| `"document"` | Another file is in front. The path is `None` when there is none | `files` |
| `"selection"` | The cursor, the selection or the text changed | `text` |
| `"unload"` | The plugin is turned off or starts again. The function takes nothing and has one second | None |

- All but `"unload"` give the path of the file. What was open before the plugin started is not told.
- The editor does not wait for a plugin. It tells it one thing at a time, and many changes of the text that came in the meantime are
  told once.
- A function that fails, or gives no answer for 5 seconds, ends the plugin, as with a command.
- `editor.status(text, detail="", run=None)` takes the place of the text of before, and an empty text takes it away. `detail` shows under
  the mouse, after the name of the plugin, and `run` is called at a click. A long text is cut, and in a narrow window it is left out.

A permission is only about what the editor sends by itself. A plugin runs with your access to the computer: with no permission at all it
can still read your files, and ask for the text of an open one with `editor.call`.

## 6. More files, and things to remember
Code in another file of the folder loads with `import`. Data goes in a file too, and `editor.folder` is the folder of the plugin:

```python
import json
from pathlib import Path

FILE = Path(editor.folder) / "count.json"


def count():
    times = json.loads(FILE.read_text()) + 1 if FILE.is_file() else 1
    FILE.write_text(json.dumps(times))
    editor.log(f"Used {times} times")


editor.command(id="hello.count", title="Count this", run=count)
```

A new version of the plugin takes the place of the whole folder, and the old one goes to the Recycle Bin. So keep there only what can be
lost.

The plugin runs with the Python of the computer. A package that you installed with `pip` works for you, and is missing for others.

## 7. Work that takes long
A command or a panel that gives no answer for 5 seconds is ended. Time that the editor takes for a call does not count. Put long work in
a thread:

```python
import threading
import time


def work():
    time.sleep(6)
    editor.log("The long work is done")


editor.command(id="hello.work", title="Work for long", run=lambda: threading.Thread(target=work, daemon=True).start())
```

The time is the setting *Time without an answer*.

## 8. When it breaks
The editor goes on. The page *Plugins* shows the error with its file and line, and **Open code** goes there. Correct it and save: the
plugin starts again.

## 9. Give it to others
`plugin.json` says what people see before they add it:

```json
{
    "id": "hello",
    "name": "Hello",
    "description": "Says hello",
    "version": "1.0.0",
    "entry": "main.py",
    "permissions": ["files"]
}
```

- `id` has only letters, numbers and `-` `_` `.`. All but `description` and `permissions` must be there.
- `permissions` has only what the events of part 5 need. Leave it out when you use none of them.
- Put the folder in a public repository on GitHub, with `plugin.json` at its root. Or make a `.zip` of it. The limit is 16 MB.
- Others click **Add** in the page *Plugins*, and give the address, the folder or the `.zip`.
- To give out a new version, write a higher `version` in `plugin.json` and push it to the main branch. The page *Plugins* of the others
  looks for it when it opens, or with the button **Look for new versions on GitHub**. One click on **Update to ...** gets it. Nothing
  is updated by itself.
- A new version that asks for more `permissions` than the person gave shows them first, and the old one goes on until the person agrees.

A plugin can do on the computer all that you can. The editor asks each person before it runs one for the first time. Add only plugins
that you trust.

## Plugin or mod?
A plugin runs beside the editor, so it cannot break it. A [mod](specs/mods.md) runs inside: it can also draw anything in a panel, change
the colors and act in each frame, but the window waits for it. Begin with a plugin.
