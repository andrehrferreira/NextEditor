<p align="center">
  <img src="docs/images/hero.jpg" alt="NextEditor, a native code editor built around AI agents, beside a picture of its window" width="100%">
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-Apache_2.0-1f51fb.svg" alt="Apache License 2.0"></a>
  <a href="#install"><img src="https://img.shields.io/badge/Windows-10%2F11_x64-1f51fb.svg" alt="Windows 10/11 x64"></a>
  <a href="docs/linux.md"><img src="https://img.shields.io/badge/Ubuntu-24.04_x64-1f51fb.svg" alt="Ubuntu 24.04 x64"></a>
  <a href="src/"><img src="https://img.shields.io/badge/C%2B%2B-23-1f51fb.svg" alt="C++23"></a>
  <a href="https://ziglang.org/download/0.15.2/release-notes.html"><img src="https://img.shields.io/badge/Zig-0.15.2-1f51fb.svg" alt="Zig 0.15.2"></a>
  <a href="#connect-an-ai-agent"><img src="https://img.shields.io/badge/MCP-server-1f51fb.svg" alt="MCP server"></a>
  <a href="#status"><img src="https://img.shields.io/badge/Status-early_development-1f51fb.svg" alt="Early development"></a>
</p>

<p align="center">
  <a href="#install"><b>Install</b></a> ·
  <a href="#from-a-folder-to-agents-at-work">How it works</a> ·
  <a href="#connect-an-ai-agent">Connect an AI agent</a> ·
  <a href="#reference">Reference</a> ·
  <a href="docs/">Documentation</a>
</p>

NextEditor is a code editor for Windows and Linux that looks and works like VS Code. It is one C++ program drawn on the GPU, with no Electron and no browser inside. The editor, the terminal, git and the panel of the AI agent are native code in the same process.

VS Code slows down when several AI agent tabs are open at once. We wrote NextEditor to keep its layout, colors and shortcuts, and to rebuild the part that hurts. It is not a full VS Code clone. It covers the basics and grows as real needs appear.

<p align="center">
  <img src="docs/images/editor.png" alt="The explorer with git colors, a TypeScript file, a conversation with Claude, six agents at work with their faces, steps and tokens, and the account with its usage in the status bar" width="100%">
</p>

## In pictures

All of them are the real editor, on an invented project.

<table>
  <tr>
    <td align="center" width="50%"><img src="docs/images/permission.jpg" alt="Claude asks before it changes a file, and shows the change"><br>Claude asks before it changes a file</td>
    <td align="center" width="50%"><img src="docs/images/changes.jpg" alt="The Source Control view beside a TypeScript file"><br>Git changes beside the code</td>
  </tr>
  <tr>
    <td align="center" width="50%"><img src="docs/images/mod.jpg" alt="A Python mod and the panel that it adds"><br>A Python mod and its panel</td>
    <td align="center" width="50%"><img src="docs/images/commands.jpg" alt="The command palette over a file"><br>The command palette</td>
  </tr>
</table>

## From a folder to agents at work

Build it, open it, and register the command `next` once. The editor offers it when it opens, or do it yourself:

```powershell
zig build
zig-out\bin\nextupdate.exe                 # copies the build to app\current and opens it
app\current\nexteditor.exe --register      # adds "next" to new terminals
next C:\code\tidewatch                     # opens a folder
```

Press `Alt+Y` and write what you want, such as:

> The chart shows high water one hour late in summer. Find out why and fix it.

Claude reads the code and asks before it changes a file. When it starts agents, the column beside the chat shows each one with its own face, what it is doing and its tokens in and out. You can stop one with a click. A command that runs in the background has a row there too, with its time and its output, until it ends.

The editor can also be changed while it runs. Save this as `%APPDATA%\NextEditor\mods\tide_table.py` and the panel appears, without a restart:

```python
import editor
from editor import ui

TIDES = {
    "Porto Azul": "14:42",
    "Cape Wren": "08:18",
    "Sandpiper Bay": "20:05",
}


def draw():
    for station, time in TIDES.items():
        ui.value(station, time)
    if ui.button("Open tides.ts"):
        editor.call("open", path="src/forecast/tides.ts")


editor.panel("High water today", draw)
```

## What is inside

- **The VS Code look.** Activity bar, side bar, tabs, bottom panel, status bar and command palette, with familiar shortcuts.
- **Files and chats side by side.** A conversation is a tab like a file. Editor groups split the window right or down. A tab can have a window of its own, also on another screen. [How it works](docs/specs/workbench-windows.md).
- **Agents you can see.** Each one has a face, its steps and its tokens.
- **A board for what waits for you.** Questions with ready answers, the agents at work and the queue, in one tab. Only you can answer there. [How it works](docs/specs/board.md).
- **Accounts and limits.** Each project keeps its Claude account. The status bar shows the plan and how much of the limit is used.
- **Claude across windows.** A conversation in one project can ask the one in another window to go on.
- **One push for all.** Push All, or one request to Claude, sends the project and its submodules in the right order, and says what went and what did not.
- **SSH keys once.** Type the passphrase, and git push, pull and fetch work for 24 hours in every window, also after a restart. Windows encrypts it for your user.
- **Nothing lost on restart.** A new build replaces the old one, and tabs, unsaved text, terminals in their folders and conversations come back.
- **Feels like home.** Import your settings from VS Code.

## Install

Open the `.msi` of the [newest release](https://github.com/andrehrferreira/nexteditor/releases/latest). It installs for you only, without an administrator. It is not signed, so Windows can show "Windows protected your PC": choose **More info**, then **Run anyway**. When there is a newer version, the button **Upgrade** at the bottom of the window installs it.

For Ubuntu, see [NextEditor on Linux](docs/linux.md).

To build it from the source you need:

- Windows 10/11 x64
- [Zig 0.15.2](https://ziglang.org/download/0.15.2/release-notes.html) exactly, which is also the C++ compiler
- [Git](https://git-scm.com/)
- [Python 3.11+](https://www.python.org/), for the editor tools of the agents, plugins and the tests
- The command-line program of Claude Code, `claude`, already logged in

```powershell
git clone https://github.com/andrehrferreira/nexteditor.git
cd nexteditor
zig build
zig-out\bin\nextupdate.exe
```

The first build needs the internet: Zig downloads what it needs, such as the Python that runs the mods.

The editor in use never runs from the folder of the builds. After the next `zig build` it shows **Restart to update** in the status bar. It puts itself in the Start menu, so the search of Windows finds it. `--register` also puts "Open with NextEditor" in the menu of the Explorer and opens a `.next-workspace` with a double click ([spec](docs/specs/workspace-files.md)), and `--unregister` takes all of it back.

## Connect an AI agent

The agent inside the editor has the editor as its tools from the start. Any other MCP client can drive it too, through [`python/nexteditor_mcp.py`](python/nexteditor_mcp.py). Change the two paths to yours:

```json
{
  "mcpServers": {
    "nexteditor": {
      "command": "python",
      "args": [
        "C:\\code\\nexteditor\\python\\nexteditor_mcp.py",
        "C:\\code\\tidewatch"
      ]
    }
  }
}
```

- **It reads what you see.** `status`, `documents`, `files` and `code` give the text as it is on the screen, saved or not.
- **It changes it safely.** `change_code` is one step of undo, and it is not in the file until `save`.
- **It can look.** `screenshot` returns a picture of the window.
- **It can talk to other windows.** `windows` lists them, and `send_message` says something to one of their conversations.
- **It has limits.** `window_input` is refused on the agent panel, the terminal, the settings and the page of the plugins.

The same operations are in the Python module [`nexteditor`](python/nexteditor.py). `nexteditor.exe --operations` lists them all.

## Status

NextEditor is in **early development**. Formats and settings can change at any time.

| Area | Today |
|---|---|
| **Platform** | Windows 10/11 x64 with Direct3D 11. Ubuntu 24.04 x64 with OpenGL, where [some parts are missing](docs/linux.md#what-is-not-there-yet). macOS is not started |
| **Window and workbench** | Works: activity bar, side bar, tabs, editor groups, tabs in windows of their own, panels |
| **Text editor** | A basic version works. Monaco-class features are planned |
| **Terminal** (ConPTY, WSL): several with names, side by side, long lines that wrap at each width, search, links to files, programs with a mouse | Works |
| **Explorer and search in files** | A basic version works |
| **Git** | Changes, stage, commit, branches, history, marks beside the lines and the diff, side by side or in one column, work |
| **Pull requests** | The list, the page, the notices, the review by Claude and the draft of its comments work, for GitHub and GitLab. Approval and merge are planned |
| **Claude, accounts, work of its agents** | Works |
| **SSH key vault, settings import from VS Code** | Works |
| **Mods, MCP server** | Work |
| **Plugins in separate processes** | Being adapted |
| **Update and reopen** | Works, with builds of this computer and with the releases of GitHub |
| **Language servers** | New: errors, completion, hover, definition, references, rename and format, with the server that you install |
| **Other AI providers, choice of model by task, assistant** | Planned |
| **Pictures in their tab, preview of Markdown** | Work |
| **Limits for what agents use of the computer, mod panels as tabs, reports of crashes and hangs** | Work |

What changed so far is in the [changelog](CHANGELOG.md). Phases and order are in the [roadmap](docs/roadmap.md).

## Reference

<details>
<summary><b>Commands and shortcuts</b></summary>

The command palette (`Ctrl+Shift+P`) lists every command.

| Keys | Does |
|---|---|
| `Ctrl+P` | Go to file |
| `Ctrl+Shift+P` | Command palette |
| `Ctrl+B`, `Ctrl+J` | Show or hide the side bar, the bottom panel |
| `Ctrl+Shift+E`, `F`, `G` | Explorer, Search, Source Control |
| `Ctrl+C`, `Ctrl+X`, `Ctrl+V`, `Shift+Alt+C` | On a file of the explorer: copy it, cut it, paste, copy its path |
| ``Ctrl+` ``, ``Ctrl+Shift+` `` | Show or hide the terminal, open one more. It is the key left of `1`, which is `'` on a keyboard of Brazil |
| `Ctrl+Shift+5`, `Alt+Left`, `Alt+Right` | Split the terminal in two side by side, go to the one beside it |
| `Ctrl+F`, `Ctrl+H` | Find in the file, and replace. In the box: `Alt+C` case, `Alt+W` whole word, `Alt+R` regular expression, `Alt+L` only in the selection |
| `Alt+Up`, `Alt+Down`, `Shift+Alt+Up`, `Shift+Alt+Down` | Move the lines, copy them. Join and sort are in the command palette |
| `Ctrl+/` | Make the lines a comment, and back |
| `Ctrl+\` | Split the editor to the right |
| `Ctrl+Shift+V`, `Ctrl+K V` | Preview of Markdown in place, beside the text |
| `Ctrl` and the wheel, a click, a drag | On a picture (PNG, JPEG, GIF, BMP, ICO, TIFF, WebP, SVG): zoom around the mouse, fit it or show its own size, move it. The keys of the zoom do it too while the mouse is over it |
| `Left` and `Right`, `Ctrl+C`, `Space` | On a picture: the one before and the next of its folder, copy it, stop or play a GIF or WebP that moves. The same buttons are over it while the mouse is there |
| `Ctrl+1`, `2`, `3` | Go to an editor group |
| `Ctrl+Tab`, `Ctrl+Shift+T` | Next tab, reopen a closed one |
| `Ctrl+=`, `Ctrl+-`, `Ctrl+0` | Zoom in, out, back |
| `Ctrl+,`, `Ctrl+Shift+X` | Settings, Plugins |
| `Alt+Y`, `Alt+Shift+Y` | Write to the agent, new conversation |
| `Alt+K` | Mention the selected lines to the agent |
| `Ctrl+Alt+B` | Show or hide the agent |
| `Shift+Tab` | In the message box: what Claude may do by itself |

</details>

<details>
<summary><b>Settings files</b></summary>

Settings are plain JSON in three layers, the later one winning. The Settings page writes them, and describes each one.

| Layer | File |
|---|---|
| Default | [`settings/editor-default.json`](settings/editor-default.json), beside the program |
| User | `%APPDATA%\NextEditor\settings.json` |
| Folder | `.nexteditor/settings.json` in the open folder |

</details>

<details>
<summary><b>Mods, plugins and Python</b></summary>

- **Mods** are Python that runs inside the editor. A `.py` file in `%APPDATA%\NextEditor\mods` runs at once. One in `.nexteditor/mods` of a folder runs after you allow it. A mod adds commands, panels and colors, and runs again when you save it. Start from [`python/mods/example_mod.py`](python/mods/example_mod.py). All they can do is in [`docs/specs/mods.md`](docs/specs/mods.md).
- **Plugins** are folders with a manifest and a `main.py`. Each runs in its own process, so a broken one cannot take the editor down, and asks for each permission it needs. [Write a plugin](docs/plugins.md) shows how, step by step.
- **Python** scripts control a running editor with the module `nexteditor`.
- **MCP servers** of your Claude Code are listed in the chat (`/mcp`), where you add one, remove it, turn it off or connect it again.

</details>

<details>
<summary><b>AI agents and accounts</b></summary>

NextEditor starts the official command-line program of each provider and talks to it over its own protocol. Each program does its own login: **the editor never reads or stores your credentials.**

| Provider | Program | Protocol | Status |
|---|---|---|---|
| **Claude** | `claude` | stream-json | Works |
| **Antigravity** | `agy acp --stdio` | [Agent Client Protocol](https://agentclientprotocol.com/) | In the code, switched off until it is tried with the real program |
| **Gemini** | `gemini --acp` | Agent Client Protocol | Planned |
| **OpenAI Codex** | `codex app-server` | JSON-RPC | Works, with the login of ChatGPT that Codex has |
| **Kimi** | `kimi acp` | Agent Client Protocol | Planned |
| **opencode** | `opencode acp` | Agent Client Protocol | Works |

Any other agent that speaks the Agent Client Protocol will be added with a few lines of configuration, not with code.

- **Accounts.** Each account has its own folder, so logins never mix.
- **One account for each project.** The account chosen in a window belongs to the folder of that window. It comes back with it, and no other window changes. A folder without a choice starts with the last account that was chosen.
- **Changing account.** The same conversation goes on under the other account of that provider.
- **Changing provider.** The editor keeps the conversation in a neutral form and hands it to the next AI (e.g. Claude Code ↔ Codex), with the files that were touched and the open task.

</details>

<details>
<summary><b>Update and reopen</b></summary>

NextEditor is meant to be used to build NextEditor, so a restart has to cost nothing. A second program, `nextupdate.exe`, does the swap:

1. The editor saves its state: folder, tabs, cursors, scroll, unsaved text, panels, terminals and agent conversations.
2. `nextupdate.exe` waits for the editor to close, keeps the current build as a fallback and puts the new one in place.
3. It opens the editor again, which restores the saved state and resumes the conversations.
4. If the new build does not start, the previous one comes back by itself.

The design, and what survives a restart in each phase, is in [`docs/specs/update-and-reopen.md`](docs/specs/update-and-reopen.md).

</details>

<details>
<summary><b>Architecture</b></summary>

```
Workbench     activity bar · side bar · tabs · panels · status bar · palette
Features      code · agent · terminal · git · mods · plugins · settings
Control       remote (Python, MCP, tests)
Foundation    platform (window, files, processes) · Dear ImGui · Direct3D 11 or OpenGL
```

- **One process for the interface.** Text, agents, terminal and git are drawn by the same native code, with no web view and no message passing between them.
- **Separate processes for what can fail.** AI programs, plugins, shells and language servers never run inside the editor.
- **Plain files.** Settings, sessions and plugin manifests are JSON that you can read, edit and keep in git.

More: [`docs/architecture.md`](docs/architecture.md). Decisions and their reasons: [`docs/decisions/`](docs/decisions/).

</details>

<details>
<summary><b>Repository layout</b></summary>

| Folder | What is in it |
|---|---|
| [`src/`](src/) | The editor (C++23) |
| [`python/`](python/) | The `nexteditor` module, the mods and plugin runtime and the MCP server |
| [`plugin_template/`](plugin_template/) | A minimal plugin to copy |
| [`settings/`](settings/) | Default settings, with every option described |
| [`assets/`](assets/) | Program icon and interface icons |
| [`tests/`](tests/) | Tests that drive the real editor from Python |
| [`scripts/`](scripts/) | Lint, tests, the other checks and the pictures of this page |
| [`bin/`](bin/) | The command `next` for terminals |
| [`docs/`](docs/) | Vision, architecture, decisions, specs, roadmap and pictures |
| [`thirdparty/`](thirdparty/) | Vendored libraries |

Inside `src/`:

```
src/
├── app/        Program start, documents, commands
├── ui/         Workbench, theme, widgets, command palette
├── code/       Text buffer, text view, syntax highlighting
├── agent/      AI agents: link, accounts, conversations, timeline
├── mods/       Python inside the editor
├── terminal/   Terminal emulator over ConPTY
├── plugins/    Plugin host, manifest, permissions
├── git/        Changes, stage, commit, SSH key vault
├── pulls/      Pull requests of GitHub and GitLab, through gh and glab
├── rulebook/   Rulebook of the folder, lessons and memory
├── update/     nextupdate.exe and the search for a new build
├── remote/     Control channel used by Python, MCP and the tests
├── settings/   Settings files, the settings page, import from VS Code
└── platform/   Window, files, processes, clipboard, crash reports
```

</details>

<details>
<summary><b>Quality and CI</b></summary>

```powershell
python scripts/setup.py      # once: the tools of the lint and the git hooks
python scripts/gate.py       # build, lint and tests
python scripts/readme_picture.py   # the pictures of this page, after a build (needs Pillow)
```

- **No warnings.** `-Wall -Wextra -Werror` in all of our own code, and `clang-tidy` for mistakes.
- **Tests on the real program.** The suites in [`tests/`](tests/) open the editor and use it through the control channel.
- **Looks are checked by picture.** A change to the interface is verified on a screenshot, not only by a test.
- **CI.** The workflows build and lint on each push, run the tests in four parts at the same time, each with that build, search for secrets and known flaws in the packages, and run CodeQL.

</details>

<details>
<summary><b>AI-driven development</b></summary>

The repository is set up so AI agents can work on it end to end:

- **Rulebook.** Tasks, decisions and learnings go through the `rulebook` MCP server, registered in [`.mcp.json`](.mcp.json). Rules are in [`AGENTS.md`](AGENTS.md) and [`CLAUDE.md`](CLAUDE.md), tasks in `.rulebook/tasks/`.
- **A scriptable editor.** An agent can start the editor, drive it and take a picture of the result, so a change is checked on the real program.

</details>

<details>
<summary><b>Third-party dependencies</b></summary>

| Library | Use | License |
|---|---|---|
| [Dear ImGui](https://github.com/ocornut/imgui) (docking) | Interface | MIT |
| [nlohmann/json](https://github.com/nlohmann/json) | JSON | MIT |
| [stb](https://github.com/nothings/stb) | Images and fonts | MIT / public domain |
| [CPython](https://www.python.org/) 3.13 | Mods | PSF |
| [GLFW](https://www.glfw.org/), [libcurl](https://curl.se/libcurl/) | Window and requests on Linux, from the system | zlib, curl |
| [Lucide](https://lucide.dev/) | Icons | ISC |

Much of the base (agent client, terminal, window, theme) started in the editor of UzEngine, by the same author, also under Apache 2.0.

</details>

## Documentation

| Where | What |
|---|---|
| [Vision](docs/vision.md) | The problem, the goals and what is left out |
| [Architecture](docs/architecture.md) | Modules, processes and data flow |
| [Decisions](docs/decisions/) | Architecture decision records |
| [Specs](docs/specs/) | Design of each feature |
| [Roadmap](docs/roadmap.md) | Phases and tasks |
| [Linux](docs/linux.md) | Install on Ubuntu, and what is missing there |
| [Changelog](CHANGELOG.md) | What changed for the people who use it |

## Contributing

NextEditor starts as a personal tool, so the author's daily use decides the priorities. Issues and pull requests are welcome. For anything beyond a small fix, open an issue first. Commits follow Conventional Commits (`feat`, `fix`, `docs`, `refactor`, `perf`, `test`, `build`, `ci`, `chore`).

NextEditor is an independent project. It is not affiliated with Microsoft, Anthropic, OpenAI, Google or any other company named here.

## License

[Apache License 2.0](LICENSE). Copyright 2026 Andre Ferreira.

<p align="center">
  <br>
  <img src="assets/icon.png" alt="NextEditor icon" width="64"><br>
  <sub>NextEditor, by <a href="https://github.com/andrehrferreira">Andre Ferreira</a></sub>
</p>
