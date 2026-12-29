# Update and reopen

## Goal

Restart the editor to use a new build, and continue as if nothing had happened.

## What comes back

| State | Phase 1 | Phase 2 |
|-------|---------|---------|
| Folder, window position and size, maximized | yes | yes |
| Tabs, their order and the active one | yes | yes |
| Cursor, selection and scroll of each file | yes | yes |
| Text that was not saved, including files without a name | yes | yes |
| Side bar, bottom panel, agent column and their sizes | yes | yes |
| Agent conversations, account, model and the message being typed | yes, resumed | yes |
| An agent answer that was in progress | continued with a new message | keeps running |
| Terminal: shell and its last 300 lines, without their colors. It opens in the folder of the editor | yes | yes |
| Terminal: the program that was running | no | keeps running |
| Undo history | no | yes |

Phase 2 gives each shell and each AI program a keeper, a small process without a window that holds it ([nexthost](nexthost.md), [0007](../decisions/0007-one-host-for-the-user.md)). The editor connects to the keepers, so its restart or its crash does not end them.

## Session file

One JSON file per folder in the user profile, written to a new file and then renamed, so it is never half written. It is saved at most one second after a change and once more when the editor closes. Unsaved text goes to files of its own beside it. It holds no credentials.

## Accounts

`assistant.json` keeps the accounts and the open conversations of every folder, and all the windows write it.

| Part of the file | What it is |
|------------------|------------|
| `accounts`, `automatic` | The list, and the switch to another account at a limit. The same for every folder |
| `account` | The last one that the person chose. Only a folder that was never open starts with it |
| `projects.<folder>.account` | The account of the folder: new conversations and the status bar use it |
| `projects.<folder>.open[].account` | The account that has the file of the conversation, which goes on there after a restart, with the same session |
| `projects.<folder>.open[].goesWith` | Another account was chosen, and the conversation goes there with its next message |

- A choice of the person, or the change at a limit, is only for the folder of that window.
- A window reads the file again and changes only its part each time that it writes. `assistant.json.lock` gives the turn to one window at a time.
- A file of before has no `projects.<folder>.account`. The folder takes the account of its open conversations, the active one first, and `account` when there is none.

## The restart

```
person, agent or command "Restart to update"
  │
  ▼
nexteditor.exe   saves the session
                 starts nextupdate.exe with its own process id, the new build and the folder
                 closes, without asking about unsaved text, because it is in the session
  │
  ▼
nextupdate.exe   waits until the editor has closed (limit: 30 s, then it stops and says why)
                 moves the current build to previous/ and puts the new one in place
                 starts nexteditor.exe <folder> --ready <signal>
                 waits for the signal "I am ready" (limit: 20 s)
                 opens every window that closed in this way, one after the other. The one that asked
                 comes last, so that it is in front
  │
  ├── signal came ──► ends
  └── the editor closed or no signal ──► puts previous/ back, starts it again
                                         and with the reason, which the editor shows
```

## The other windows

Each window is a process of its own, with a file in `windows/` that has its process id as the name and its folder as the text. The file goes away when the window closes. Windows does not delete a file while somebody reads it, such as another window that opens or an antivirus, so the editor tries again for up to 2 s (`RemoveEntry`). A file that stayed would open a window again that the person closed.

| Case | What happens to the other windows |
|------|-----------------------------------|
| Restart without a new build | They stay open. Nothing in them stops |
| Restart into a new build | The updater asks them to close, as the button does, but its message says that they open again (`kClosesToReopen`), so they do not ask about the work in them. They write their sessions, and the updater opens each one again in its folder, with `--ready`, so that an agent that was working goes on |
| One of them does not close in 30 s | The build is not changed. The ones that closed open again, and the message says why |
| A window was killed, or the computer lost its power | Its file stays in `windows/`. The next window of that folder sees it, however it is opened, and the agent goes on with its work. After a person closes the window, the agent waits. A window counts as ended from the moment in which it has an exit code, also while Windows still takes it down, which can take seconds on a full computer. One that a person closes took its file away before that |
| A person closes a window in which Claude, an agent or a command in the background works | It asks first (`Host::asksFirst`), and says what stops. A quiet window closes at once. The question about what is not saved comes after it |

Windows ends everything that an editor started when that editor ends: the shells, Claude Code and what they start. A window that an agent or a terminal opened would end too, so a window that a person can see starts again as a child of the desktop, and the first process ends (`StartApart` in `src/platform/process.cpp`). The hidden editor of an agent stays a child, because it has to end with the agent. The job of the editor does not let children leave it, because Git Bash would then take out everything that it starts.

After a crash, "Yes" opens the window again with the arguments that every window of it gets, such as `--settings`. The editor gives them to the process that writes the report.

## The Start menu

The search of Windows finds only what has a shortcut in the Start menu. The installed editor writes its own each time that it starts, in the Programs folder of the user (`src/platform/shortcut.cpp`):

| Part | Value |
|------|-------|
| Name | `NextEditor.lnk` |
| Program and icon | `app/current/nexteditor.exe` |
| Working folder | The folder that holds `app/`, and never `app/current` |
| AppUserModelID | `NextEditor`, the same as its windows, so that the task bar puts them together |

- A shortcut that is right stays as it is. One with another program, icon, folder or ID is corrected, and what the person added to it, such as arguments, stays.
- One that the person deleted comes back with the next start.
- A build in `zig-out/`, a hidden window and one with `--settings` write none. `--start-menu <folder>` gives a check a folder of its own.

## Where a new build comes from

1. **Local build** (first): the editor sees that `zig build` made a newer program and shows "Restart to update" in the status bar. An agent can ask for the same through the control channel.
2. **GitHub release** (after the first release): download, check of the SHA-256, same swap. The person decides whether it is automatic.

## The program in use

Windows locks a running program, so the build must not write over it. `zig build` writes to `zig-out/`; the editor in use runs from its own folder (`app/current/`) and `nextupdate.exe` copies from one to the other.

- **A build that a person starts** from `zig-out/bin` opens `app/current` with the same arguments, when there is one, and ends. A hidden editor stays the build that was started, because it is there for a check of that build.
- **Its working folder:** Windows does not move a folder that a program is in, and the Explorer starts a program in the folder of the program. The updater would get that folder from the editor and could not change the build. So the installed editor goes to the folder that holds `app/` when it starts in `app/current`.

## Done when

- [x] A test opens files, types without saving, restarts, and finds the same tabs, cursors, scroll and text.
- [x] A test gives it a build that ends at once, and the previous one comes back with the reason on the screen.
- [x] A test kills the editor and it opens with the session of at most one second before.
- [x] A window that was opened from inside of another one stays open when that one restarts, and its agent does not stop.
- [x] A restart into a new build brings two windows back, and the agents of both go on in the same conversation.
- [x] A window that was killed goes on with the work of its agent when it is opened by hand.
- [x] The installed editor writes its shortcut and corrects a wrong one. A build and a check write none.
- [x] An editor that began in `app/current`, as the Explorer starts it, gets a new build.
- [x] A window opens again after a crash with the same `--settings`.
- [ ] An agent conversation asks for the restart and continues after it.
