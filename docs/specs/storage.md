# Storage: where projects keep temporary files and caches

## Goal

Every project leaves folders of temporary files, caches and builds on the disk that it is on. The person chooses where those go, and each project has a folder of its own there. A page shows what is there, how big it is, and moves it or cleans it when the person says so.

## What the person sees

| Where | What |
|-------|------|
| `storage.temp-folder` | Folder for temporary files, such as `L:/NextCache`. Empty by default: as without this feature |
| `storage.build-folder` | Folder for the caches of builds, such as `W:/NextCache`. A fast disk is better: a build reads thousands of small files |
| `storage.folders` | More folders of a project that the page shows, from the folder of the project, with a comma between them: `renders, tools/old` |
| Settings, section **Storage** | Under these settings, the folders of a project with their size and the buttons **Move** and **Clean** |

The first two count only from the settings of the user, and for what starts from then on. Nothing that is there already is moved by them.

## The folder of a project

```
L:/NextCache/Game-fb29390b5fb3034e/temp/                     what programs write in TEMP
W:/NextCache/Game-fb29390b5fb3034e/python/                   compiled files of Python of this project
W:/NextCache/Game-fb29390b5fb3034e/moved/tools+out/out/      what the person moved from tools/out
W:/NextCache/shared/zig, pip, npm                            what is downloaded or the same for all projects
```

The name is the one of the folder and a number of its whole path, the same that the session has, so two projects with one name are apart. Both settings can name the same place.

## What programs get

All that the editor starts gets these variables: terminals, agents of all makers with their MCP servers, plugins, commands and git. One list is made in `src/storage/places.cpp`, and `OwnVariables` in `src/platform/process.cpp` puts it with those of the editor. The editor itself, nexthost and other windows keep their own.

| Variable | Folder | How it was proven |
|----------|--------|-------------------|
| `TEMP`, `TMP`, `TMPDIR` | `temp` | Windows takes the first two, and the programs of Git Bash the third one |
| `ZIG_GLOBAL_CACHE_DIR` | `shared/zig` | `zig env` says it. Only packages and compiled parts of Zig are there |
| `PYTHONPYCACHEPREFIX` | `python` | `sys.pycache_prefix`, in the documentation of Python |
| `PIP_CACHE_DIR` | `shared/pip` | `pip cache dir` says it |
| `npm_config_cache` | `shared/npm` | `npm config get cache` says it |

Left out, because a script could look for its result in the old place, or because it is not proven:

| Variable | Why |
|----------|-----|
| `ZIG_LOCAL_CACHE_DIR` | Scripts look into `.zig-cache`: `scripts/tools.py` of this project does, and without its notes a build could take an old object and say that it went well. **Move** on `.zig-cache` saves the same space and changes nothing for them |
| `CARGO_TARGET_DIR` | The programs that were built would be in another place |
| `CARGO_HOME`, `GRADLE_USER_HOME`, `NUGET_PACKAGES`, `YARN_CACHE_FOLDER` | They hold more than a cache: programs, settings, or packages that the project names by their path |
| `UV_CACHE_DIR` | uv links its packages from there, and on another disk it copies them |

- **A variable that the person set wins.** `TEMP` always has a value: the one of Windows is not a choice, any other is, and one of the three that is a choice leaves all three as they are. The variable `NEXTEDITOR_STORAGE` names what the editor gave, so that an editor started from a terminal of another one does not take it for a choice.
- **The disk is missing, or cannot be written:** programs start as without the setting, and the log has one line. A disk that sleeps is asked on another thread, and a program that starts meanwhile waits at most 3 seconds for it.
- **Each start looks if the folders are there.** One that was deleted is made again. A disk that went away while the editor is open gives nothing any more, and one that comes back counts after a change of a setting or in a new window.
- What runs already keeps what it has. That is so for the programs of nexthost too, until they start again.
- The first build after the setting downloads its packages again, once for all projects, because the shared caches start empty.

## The page

The open project, or a recent one from the list. Each folder has its size, what it is, on which disk it is when that is not in the project, the age of its last change and, when it has no buttons, why. An empty one cannot be cleaned. The biggest is first, and more than three that are under 1 MB are behind one line.

- Only the project that is shown is counted, one folder after the other, on another thread. After a move or a clean the other sizes stay. **Count again** counts all.
- One thing is done at a time, and it goes on when the tab closes. Its end is on the page and in the log, and in a notice when the page is not on the screen.
- Without a folder in the settings **Move** is off and **Clean** works.

Known names are looked for down to three folders below the project: `.zig-cache`, `zig-out`, `build`, `out`, `dist`, `target`, `obj`, `tmp`, `temp`, `node_modules`, `__pycache__`, `.cache`, `DerivedDataCache`, `Intermediate` and some more (`kKnown` in `src/storage/folders.cpp`), and those of `storage.folders`, which takes no whole path, no `..`, not the project itself and nothing in `.git`. It does not look inside of what it found, of `.git` or of links.

| In the list | What it is | Buttons |
|-------------|------------|---------|
| Folder in the project | | **Move**, **Clean** |
| Moved | A link in the project to the folder of a setting, made by **Move** | **Clean** |
| Interrupted | Put aside by a move that the end of the editor cut, and the only one there is. It is first in the list | **Put Back** |
| Old | What a move did not delete any more of the old folder | **Clean** |
| Rest | It was moved, but nothing in the project leads there | **Clean** |
| Cache | What the editor gave to the programs of this project: `temp`, `python` | **Clean** |
| `shared` | What it gave to those of all projects | **Clean** |

### Which folders have buttons

Only one for which all of this is true. It is looked at again right before the work. The others are shown with the reason.

1. It is inside of the project, and no part of its path is a link. Or it is in the folder of this project under the two settings, or `shared` with only `zig`, `pip` and `npm` in it.
2. git ignores it, and no file of it is in git. Without git nothing in the project has buttons. A bare repository, and a project that the repository around it ignores, count as without git.
3. No other repository or worktree is inside: its work could be nowhere else.
4. It is not a link that something else made.
5. No folder of the two settings is inside of it.

One window at a time works on a project.

### Move

What is named `tmp`, `temp`, `.tmp` or `.temp` goes to `storage.temp-folder`, and all else to `storage.build-folder`. In the name of its new folder `+` stands for `/`, and `%2B` for a `+`.

Copy, compare the number of files, their size and the newest date, put the old folder aside, make a junction in its place, compare the old one once more, ask git if it ignores the link too, and only then delete the old one. While it is aside it is in `.next-move-<name>`, which git ignores. A fault or **Stop** before that last step puts all back and deletes the copy. In the last step the folder is already moved, so **Stop** only leaves the rest of the old one there, and the page shows it.

From the link on, programs may write into the copy. When they did and the move is put back, the copy stays as a rest and is not deleted.

Refused, with the reason: a program uses the folder, there are links inside, the disk has no room, the disk is one of the network, a rest is at the target already, a setting is empty, or it is inside of the project.

### Clean

It deletes what is inside, not to the Recycle Bin, and the folder stays, empty. An old one and a rest go whole. A link inside is taken away and what it leads to is not touched. On a folder that was moved, it cleans where it really is. **Stop** keeps what was not deleted yet. A folder that a program uses is refused.

### The question

Each button asks first, with the path, the size and what becomes free, and **Clean** says when a file is younger than a day. Enter and Escape are no. The yes comes on after 0.4 seconds, so that a double click does not answer.

### Who can press

Only the person. No tool, command or mod does it. `set_settings` refuses every setting `storage.*`, because they say where files are moved to. `window_input` is refused in Settings and while the question is open, the buttons are off while an agent uses the mouse, and `--step` presses none of them with the accounts of the person.

It costs no tokens: nothing of it goes to a conversation.

## Limits

- The mods run inside of the editor, so they have the temporary folder of the editor.
- A cache that is set in a file, such as `pip.ini` or `.npmrc`, loses to the variable. Set the variable instead, or leave `storage.build-folder` empty.
- The editor closes during a move: it waits at most 5 seconds until all is put back. When that is not enough no file is lost, and the page shows what is left, with **Clean** or **Put Back**.
- Files with several names (hard links) count once for each name.
- When git does not ignore the link in the place of a folder, the move is put back. git 2.55 ignores it with a pattern such as `tmp/` too.

## Checks

All only with folders inside of `zig-out/tests`.

- `tests/test_storage.py`: a terminal, agents, a command and git get the variables, both settings empty change nothing, a choice of the person wins, a missing disk and one that goes away, and an editor that starts inside of another one.
- `tests/test_storage_folders.py`: what is found, each reason to refuse, and a move or a clean that is stopped, cut or disturbed at each step.
- `tests/test_storage_page.py`: the buttons, the question, **Stop**, closing the tab and the editor during a move, and that no agent, mod or script can press.
