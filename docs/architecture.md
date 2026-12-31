# Architecture

This is the target design. What already works is in the [README](../README.md#project-status).

## Modules

| Folder | Does | Depends on |
|--------|------|------------|
| `platform/` | Window, Direct3D 11 or OpenGL, files, processes, clipboard, reports of crashes and hangs ([spec](specs/reports.md)). On Linux `x_linux.cpp` takes the place of `x.cpp` ([Linux](linux.md)) | Windows or Linux |
| `ui/` | Theme, widgets, workbench, command palette, the emoji of the system in their colours | platform, Dear ImGui |
| `settings/` | Settings files (default, user, folder) and their page, and the files that open a project ([spec](specs/workspace-files.md)) | platform |
| `storage/` | Where temporary files and caches of builds of a project go, and what finds, moves and cleans them ([spec](specs/storage.md)) | platform |
| `code/` | Text buffer, text view, find and the commands for lines ([spec](specs/code-editor.md)), highlighting, preview of Markdown, pictures in their tab | ui, settings |
| `lsp/` | Language servers: the program of each language, the files that it gets and the errors that it finds ([spec](specs/language-servers.md)) | platform, code, settings |
| `terminal/` | Terminal emulator over ConPTY or a pty, the shells of this computer side by side, each one back in its folder after a restart, wrapping of long lines at each width, signs from the fonts of the system, search and links in the text | platform, ui, settings |
| `git/` | State of the repository, stage, commit, branches, history, diff, pull that only moves the branch forward, with a stop and a limit of time, push with the submodules ([spec](specs/push-all.md)), passphrases of SSH keys ([spec](specs/ssh-keys.md)) | platform |
| `pulls/` | Pull requests of GitHub and merge requests of GitLab, through `gh` and `glab`: reader, list, page, notices, the review by Claude and the draft of its comments ([spec](specs/pull-requests.md)) | platform, ui, agent |
| `agent/` | Link to each AI, accounts, conversations, timeline, the notes of Claude for all accounts ([spec](specs/learning-and-memory.md#the-notes-of-claude-code)) | platform, ui, settings |
| `plugins/` | Plugin processes, manifest, permissions | platform, settings |
| `mods/` | Python inside the editor: mods that draw each frame and reload when saved ([spec](specs/mods.md)) | app, plugins, CPython |
| `remote/` | Control channel for Python, MCP and the tests | app |
| `app/` | Documents, commands, session, program start | all of them |

## Processes

```
nextupdate.exe ── swaps the build and starts ──► nexteditor.exe
                                                   ├── AI programs (claude, codex, gemini, ...)
                                                   ├── shells (ConPTY)
                                                   ├── plugins (python, one process each)
                                                   ├── language servers
                                                   └── git
Python / MCP client ── control channel ──────────► nexteditor.exe
MCP client ── pipe ──► nextbrowser.exe ◄── Chrome, which starts it and has extension/
```

The agents use the Chrome of the person through [an extension](specs/browser.md), which holds the limits.

Built in part, and off to begin with: the host with the windows, the events and the [AI services](specs/ai-services.md). The rest is planned ([0007](decisions/0007-one-host-for-the-user.md), [spec](specs/nexthost.md)):

```
nexthost.exe, one for the user ◄── every nexteditor.exe
  ├── state of the windows, events, keys, jobs
  ├── claude (the assistant)
  ├── nexteditor.exe --bar
  └── nextvoice.exe
nexthost.exe --keep, one for each AI program or shell ◄── the window that shows it
nexthost.exe --models, one for each window with a model of OpenRouter ◄── Claude Code of that window
```

Whatever can hang or crash runs outside the editor. If one of those programs dies, its tab says so and the editor goes on. The mods are the exception ([0006](decisions/0006-mods-inside-the-editor.md)): they run inside, and one that does not come back in time is interrupted.

## Workbench

The layout is fixed, like in VS Code, and drawn by `ui/`:

```
┌───────────────────── title bar ─────────────────────┐
│ activity │ side bar │ tabs                 │ agent  │
│ bar      │          │ breadcrumbs          │ column │
│          │          │ editor               │        │
│          │          ├──────────────────────┤        │
│          │          │ problems · output ·  │        │
│          │          │ terminal             │        │
└───────────────────── status bar ────────────────────┘
```

Every open thing is a document with an `Editor` object: a text file, the settings, a plugin page, an agent conversation. The workbench knows only that interface, so undo, save and the unsaved mark work the same way everywhere.

## Threads

The interface runs on one thread. Work that can take time (reading folders, git, search, processes) runs on others and its result is taken at the start of a frame. A frame never waits for a disk or a process.

## Files on disk

| What | Where |
|------|-------|
| Default settings | `settings/editor-default.json`, beside the program |
| User settings | user profile |
| Folder settings | `.nexteditor/` inside the folder |
| Session (see [update-and-reopen](specs/update-and-reopen.md)) | user profile, one per folder |
| Login of each AI | the folder of that AI's own program; the editor never reads it |
