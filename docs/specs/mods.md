# Mods

## Goal

Python inside the editor that changes it while it runs: save the file of a mod and the window changes in the next frame, without a restart. Why it is inside the process and not a plugin: [decision 0006](../decisions/0006-mods-inside-the-editor.md).

## Where they are

| Place | Folder | Runs |
|-------|--------|------|
| User | `mods` beside the settings of the user, such as `%APPDATA%\NextEditor\mods` | at once |
| Folder | `.nexteditor/mods` of the open folder | after the person allows it on this computer |

A mod is a `.py` file, or a folder with `__init__.py` whose other modules it imports with `from .words import WORD`. Names that start with `_` or `.` are left out. A mod of the user runs as the module `mod_<name>`, one of the folder as `folder_mod_<name>`.

The page **Plugins** in the activity bar lists them with their state, turns them on and off, allows the ones of the folder, and opens the line of an error. What the person allows or turns off is kept in `allowed-plugins.json`, beside the settings, and counts the next time too. An agent cannot allow one: `window_input` refuses that page.

Commands: **Mods: New Mod** (writes `new_mod.py` from `python/mods/example_mod.py` and opens it, in the folder of the user, or in `.nexteditor/mods` when the editor keeps no settings, and then it is allowed at once), **Mods: Open Folder** and **Mods: Reload All**.

| Setting | Default | Does |
|---------|---------|------|
| `mods.start` | on | Off leaves all of them stopped until the person turns them on. Counts from the next start |
| `mods.patience` | 2 s | How long the window waits for a mod before it stops it |

After a crash (`--after-crash`) the mods wait until the person turns them on, because one of them may have caused it. An editor without mods never starts Python.

## The API

`import editor` and `from editor import ui`. The text of `python/mods/editor/__init__.py` and `ui.py` beside the program says the same, function by function.

### editor

| Name | Does |
|------|------|
| `command(id, title, run, board=False)` | Adds a command to the palette. `run` takes no arguments. With `board=True` it is also a button at the top of the [board](board.md), such as to open a program of the project |
| `panel(title, draw, floating=False)` | Adds a panel, as a tab beside the conversation ([Panels](#panels)). `draw` runs in every frame while it is on the screen, and not while it is closed or behind another tab. The palette gets **Show** / **Hide** *title*, with the id `<mod>/panel/<title>` |
| `on(event, run)` | Calls `run` when something happens (table below) |
| `call(operation, then=None, **parameters)` | An operation of the editor, one of `nexteditor --operations`, and returns its answer |
| `document()` | The file of text in front as a `Document`, or None. While a panel is the active tab, it is the file that the person worked with before, so that a button of a panel works with it |
| `agents()` | The conversations of the window and their agents, only to read ([The agents at work](#the-agents-at-work)) |
| `agents_revision` | A number that grows when `agents()` has something new |
| `state` | A dict that the next version of the mod gets, until the editor closes or the mod is turned off |
| `theme` | The colors of the editor by name: `editor.theme["panel"] = "#402030"`. What a mod changes goes back when it ends |
| `folder` | Path of the open folder |
| `log(*values)`, `warn(*values)` | A line in the Output. `print` writes there too, and `sys.stderr` as a warning |
| `Error` | What the editor raises when a mod asks for something wrong |

Events:

| Event | Arguments | When |
|-------|-----------|------|
| `frame` | none | every frame, to draw over the window |
| `open` | path | a file was opened in a tab |
| `close` | path | its tab was closed |
| `save` | path | a file was saved in the editor |
| `document` | path, or None | the file in front changed |
| `selection` | path | its cursor, selection or text changed |
| `unload` | none | this version of the mod ends |

`Document` has `text`, `selection`, `cursor` and `anchor` (line and column, from 1), which can be read and written, and `revision` and `language`, which are only read. Each change is one step of undo, named after the mod. Writing `selection` puts the text in the place of the selection, or at the cursor when nothing is selected.

`call` answers at once. An operation of several frames, such as `files`, gives its answer to `then`. Without `then`, one that only reads raises an `Error` that says so, and one that changes something goes on and returns None.

### ui

Lengths are pixels at 100 percent scale. Places `(x, y)` start at the corner of the window. A color is `"#89b9ef"`, `"#89b9ef80"`, `(137, 185, 239)` or a name of `editor.theme`, such as `"blue"`. What is not drawn again in the next frame is gone.

| Where | Functions |
|-------|-----------|
| In a panel, one under the other | `text`, `value`, `button`, `checkbox`, `slider`, `input`, `combo`, `same_line`, `separator`, `space`, `image`, `with ui.child(name, width, height)` |
| About the last control | `tooltip`, `hovered`, `clicked` |
| Anywhere, in a panel or in the event `frame` | `line`, `rect`, `circle`, `text_at`, `text_size`, `image_at`, `area`, `mouse` |

The controls of a panel raise `Error` outside of a panel. A picture is a path from the folder of the mod.

## The agents at work

`agents()` gives a list with one dict for each conversation of the window, in the order of their tabs. It is what the column Work shows, from the same count.

| Of a conversation | Is |
|-------------------|----|
| `title`, `session` | Its name, and the id of its session, empty before the first answer |
| `state` | `working`, `idle`, `1 running in the background` (instead of `idle`, with their number, while commands or agents work behind the answer), `waits for the person`, `interrupted` or `stopped at the limit of the account` |
| `active` | True for the one in which the person writes |
| `agents` | Those that work, the first one first, and then the ones that ended since the conversation opened in this window, the last one first |

| Of an agent | Is |
|-------------|----|
| `name`, `kind`, `description` | As Claude started it: its name, its type, such as `Explore`, and what it is for in a few words |
| `state` | `working`, `done`, `failed`, or `stopped` when the person, another agent or the end of its process stopped it |
| `doing` | What it does now, such as `Bash  Runs the tests`. Empty after its end |
| `since` | From when it has this state, as `time.time()` counts: when it began, or when it ended |
| `input`, `output`, `cache` | Its tokens: read for the first time, written, and read again from the cache |

How often to ask: read `agents_revision` in every frame, and call `agents()` only when the number is another one. The editor looks for changes four times a second, only while a mod asks, and the number itself costs nothing. The time that an agent works is not in it, because it would change all the time: count it from `since`.

```python
import editor
from editor import ui

seen = {"revision": 0, "chats": []}


def draw():
    if seen["revision"] != editor.agents_revision:
        seen["revision"] = editor.agents_revision
        seen["chats"] = editor.agents()
    for chat in seen["chats"]:
        for agent in chat["agents"]:
            ui.text(f"{agent['name']}: {agent['doing'] or agent['state']}")


editor.panel("Agents", draw)
```

It only reads: nothing in it talks to an agent or stops one, and changing the answer changes nothing. What an agent was told, what it says and what it answered are not in it, nor the account, because a mod can be from somebody else. Of a tool that the editor does not know, `doing` has only the name.

## Panels

A panel is a tab of the workbench as a file or a conversation: it can be dragged, split, moved to another group and closed. Its name in the operations is `mod:<mod>/<title>`, and `mod:folder:<mod>/<title>` for a mod of the open folder.

| When | Where it goes |
|------|---------------|
| The first time | A new column at the right of the conversation, or of the active tab when there is none: a quarter of the width, and at least 280 pixels at 100 percent, more with a larger text |
| The first time, with a panel alone in a column already | A tab behind that one |
| The first time, without room (a group beside it would have less than 320 pixels) | A tab behind the others of that group |
| After that | Where the person left it: group, size, order, in front or behind. What was closed stays closed until **Show** |

It never takes the keyboard, the active group, or the front of the group in which the person works. **Show** brings it to the front of its group, and the person asked for that.

The place is kept in the session of the folder. It counts after a restart and after a reload of the mod. A mod that is off, failed or gone has no tab and leaves no empty column, and its panel goes back to its place when the mod runs again, also in another start. When the groups beside it are gone too, it is placed as the first time.

A file never opens in a group that has only panels, and one group for files and conversations always stays beside them.

`floating=True` gives the panel a small window over the others instead, without a tab. It opens in the middle at each start.

## Reload

The editor looks at the folders every half second, and at once after a save in the editor. A mod whose files changed runs again at the start of the next frame, as a new module:

1. The new version runs with a copy of `editor.state`.
2. It worked: the version of before gets `unload`, and its commands, panels, colors and pictures leave. The new one takes its place, and its copy of `state`.
3. It failed: the version of before goes on running, untouched. The page Plugins, the Output and the tool `mods` give the error as `file:line: text`. The line is the last one of the mod in the trace, also for a `SyntaxError`.

Deleting the file takes the mod out. Loading and unloading happen only at the start of a frame, so a mod never takes itself out while it runs.

## When something goes wrong

- An error in a panel stops only that panel: it shows the error and **Open code**. An error in a command or an event stops only that function. The mod goes on running, with the error on the page. Saving the file starts all of it again.
- A function that does not come back in `mods.patience` is interrupted. The mod goes to `failed` with the line where it was, and its commands and panels leave until the file is saved again. The editor interrupts even a loop that catches every exception: the interrupt is `TookTooLong`, which is no `Exception`, and it comes again in each line from the second one on.
- A wait inside of Windows, such as the network, cannot be interrupted. It belongs in a thread.
- Between two calls no thread has the interpreter, so threads of a mod run. They can print, and every other function of `editor` raises `Error`: "Only the thread of the window".
- `SystemExit` and wrong values (a color that is not one, `nan`, a path out of the folder) are errors of the mod, not of the editor.

## Agents

The tool `mods` of MCP, and `mods()` of a connection of the module `nexteditor` in Python, give each mod with `name`, `path`, `state` (`waiting`, `off`, `running` or `failed`), `commands`, `panels`, `error` and `runsVersionOfBefore`. It reads the folders again first, so an agent asks for it right after writing a mod.

## Examples

A panel that counts, and a command, in `.nexteditor/mods/count.py`:

```python
import editor
from editor import ui

editor.state.setdefault("clicks", 0)


def draw():
    ui.value("Clicks", editor.state["clicks"])
    if ui.button("Add"):
        editor.state["clicks"] += 1


def upper():
    document = editor.document()
    if document and document.selection:
        document.selection = document.selection.upper()


editor.panel("Count", draw)
editor.command("count.upper", "Count: Selection to Upper Case", upper)
```

A line over the window and other colors, which go back when the mod is turned off:

```python
import editor
from editor import ui

editor.theme["panel"] = "#191a1b"


def frame():
    x, y, width, height = ui.area()
    ui.rect(x, y, width, 2, "blue")


editor.on("frame", frame)
editor.on("save", lambda path: print("saved", path))
```

## Not yet

- Shortcuts for the commands of a mod.
- The place of a floating panel after a restart.
