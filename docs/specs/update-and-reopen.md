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
| `accounts`, `automatic` | The list, and the switch to another account at a limit or a lost login. The same for every folder |
| `account` | The last one that the person chose. Only a folder that was never open starts with it |
| `projects.<folder>.account` | The account of the folder: new conversations and the status bar use it |
| `projects.<folder>.open[].account` | The account that has the file of the conversation, which goes on there after a restart, with the same session |
| `projects.<folder>.open[].goesWith` | Another account was chosen, and the conversation goes there with its next message |

- A choice of the person, or the change at a limit or a lost login, is only for the folder of that window.
- After a change of account a conversation with something unfinished goes on there by itself. Unfinished is an answer that a limit or a lost login ended, an agent or a command that still worked behind the answer, and, when the person makes the change, what a restart cut off. A new login into the account of a stopped conversation does the same. What the person stopped with Esc stays quiet until their next message, and so does a question of Claude Code about the login.
- "Change now" ends the process as a restart does, also in the middle of an answer, and never sends an interrupt first. Claude Code (2.1.358) takes a plain interrupt for a stop of its agents by the person, writes `stoppedByUser` beside their transcripts, and no later process resumes them. The next process is told once which agents ended, without those that the person stopped.
- "Send this now" on a message that waits does not stop an agent. What the answer waits for, an agent or a command, goes on behind it, and Claude reads the message in the same answer. Only when nothing can go behind it the answer is cut, and Claude Code begins with the message by itself. Other messages that were sent already go in with it, in their order. When the conversation waits for another account, it goes there now with the message.
- Esc ends the answer and no agent. One that the answer waited for goes on behind it, and the question of an agent stays. "Stop all agents", above the list, is for the agents.
- What this costs: "Send this now" costs only the message. A command that went behind the answer costs one turn of the conversation when it ends. After Esc each agent that ends later starts one turn, which reads the conversation again; "Stop all agents" is for who does not want them. After such a turn the conversation does not count as stopped any more, so what still works behind it goes on at a change of account.
- A Claude Code that does not name `interrupt_send_now_v1` in its first line cannot cut an answer without its agents. "Send this now" then waits for the end of the answer when agents work, and says so, but Esc still stops them.
- This costs one request for each such conversation and change, and a server that was left running counts as a command. A finished conversation sends nothing.
- For each agent that ends at the limit Claude Code begins a turn, and after the first one it ends them without a request and without a word. Such a turn does not count as an answer: the conversation stays stopped at the limit, and the choice of the next account comes when the turn is over.
- `accounts` and `automatic` count in every open window. Once a second a window that is drawn looks at the time and the size of the file, and reads it only when they changed. A window that rests is not woken for this: it follows when it wakes. A conversation that waits at a limit there goes on once the switch is on, as when the person turns it on in that window.
- What the person changed in a window and that is not written yet goes over what another one saved, one part of an account at a time. An account that another window took out stays in a window until no conversation of it uses it, and is not written back.
- `accounts[].login` is when a login or a logout of the editor last ended. A window that sees a later one asks Claude Code again who that account is.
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

Each window is a process of its own, with a file in `windows/` that has its process id as the name and its folder as the text. A window without a folder has a number, as the next section says, and its text is the argument that opens it again: nothing for the first one, and `--empty=2` for the second. The file goes away when the window closes. Windows does not delete a file while somebody reads it, such as another window that opens or an antivirus, so the editor tries again for up to 2 s (`RemoveEntry`). A file that stayed would open a window again that the person closed.

| Case | What happens to the other windows |
|------|-----------------------------------|
| Restart without a new build | They stay open. Nothing in them stops |
| Restart into a new build | The updater asks them to close, as the button does, but its message says that they open again (`kClosesToReopen`), so they do not ask about the work in them. They write their sessions, and the updater opens each one again in its folder, with `--ready`, so that an agent that was working goes on |
| One of them does not close in 30 s | The build is not changed. The ones that closed open again, and the message says why |
| A window was killed, or the computer lost its power | Its file stays in `windows/`. The next window of that folder sees it, however it is opened, and the agent goes on with its work. After a person closes the window, the agent waits. A window counts as ended from the moment in which it has an exit code, also while Windows still takes it down, which can take seconds on a full computer. One that a person closes took its file away before that |
| A person closes a window in which Claude, an agent or a command in the background works | It asks first (`Host::asksFirst`), and says what stops. A quiet window closes at once. The question about what is not saved comes after it |

Windows ends everything that an editor started when that editor ends: the shells, Claude Code and what they start. A window that an agent or a terminal opened would end too, so a window that a person can see starts again as a child of the desktop, and the first process ends (`StartApart` in `src/platform/process.cpp`). The hidden editor of an agent stays a child, because it has to end with the agent. The job of the editor does not let children leave it, because Git Bash would then take out everything that it starts.

After a crash, "Yes" opens the window again with the arguments that every window of it gets, such as `--settings`. The editor gives them to the process that writes the report.

## Windows without a folder

The editor works without a folder, as VS Code does: any number of such windows can be open, and each one has its own tabs, terminals and conversations. For that a window without a folder has a number. The first one keeps the names from before the numbers.

| Number | Session | Argument |
|--------|---------|----------|
| 1 | `sessions/no-folder.json` | `--empty` |
| 2 | `sessions/no-folder-2.json` | `--empty=2` |

| Start | What opens |
|-------|------------|
| `--empty`, `--empty=N` | The window with that number and everything that it had. When another window has that number now, it is as `--new-window` |
| `--new-window` | The first number that no window has, as a new window. Of the last window with that number it takes over only where it was, its panels, the text that was not saved and a message that was typed and not sent. So no text is lost, and closing asks nothing. It starts no agent and costs no tokens |
| Without arguments, and no window is open | What the window had that closed last, a folder or none (`SessionStore::Last`) |
| Without arguments beside an open window | A new window without a folder. In the first 5 seconds of the newest window it is a double click, and only brings that window to the front |
| A window was cut off and is not open | That one goes before all of these, with everything that it had |

- **New Window** (`file.new-window`, Ctrl+Shift+N) starts one with `--new-window`, and the window that asked stays.
- **Close Folder** (`file.close-folder`, Ctrl+K F) starts one with `--new-window` too, and closes the window with the folder. It asks about what is not saved first, as **Open Folder** does.
- `recent.json` has the folders opened before. A window writes itself in front when it opens and when it closes, and one without a folder writes its argument there, so the first line is what the next start opens. A window that gave its place to another, with Open Folder, Close Folder or a restart, does not write at its end, because it can end after the new one began.

### New File and Save As

- **New File** (`file.new`, Ctrl+N) opens a text without a file, `Untitled-1`, with the lowest number that no tab has. Its path is `untitled:Untitled-1`, which nothing opens or writes: with ":" it would be a hidden stream of a file. What is typed in it is in the session and comes back with the window. An empty one goes away.
- **Save** asks for its place, and proposes `Untitled-1.txt` in the open folder, or in the folder of the user without one. The tab then shows that file. **Save All** asks for one after the other, and Cancel stops all of them.
- **Save As** (`file.save-as`, Ctrl+Shift+S) is for every file of text. The new file keeps the ends of line, the tabs and the mark of the old one, which stays as it is on the disk. A file that is open in another tab is refused.
- The question before a tab closes waits while the person chooses the place, and stays unanswered after Cancel.
- A program does not open that dialog with `save`: the answer names these texts in `withoutFile`. `change_code` with `save` is refused for them.
- What needs a folder says so: search, source control and Go to File. The terminal and the conversations use the folder of the user.

## The Start menu

The search of Windows finds only what has a shortcut in the Start menu. The installed editor writes its own each time that it starts, in the Programs folder of the user (`src/platform/shortcut.cpp`):

| Part | Value |
|------|-------|
| Name | `NextEditor.lnk` |
| Program and icon | `app/current/nexteditor.exe` |
| Working folder | The folder that holds `app/`, and never `app/current` |
| AppUserModelID | `NextEditor`, the same as its windows, so that the task bar puts them together |

- **The icon again:** its menu in the task bar and the shortcut start the editor without a folder. What opens is in "Windows without a folder": with a window open already it is one more window, without a folder.
- A shortcut that is right stays as it is. One with another program, icon, folder or ID is corrected, and what the person added to it, such as arguments, stays.
- One that the person deleted comes back with the next start.
- A build in `zig-out/`, a hidden window and one with `--settings` write none. `--start-menu <folder>` gives a check a folder of its own.

## Where a new build comes from

1. **Local build** (first): the editor sees that `zig build` made a newer program and shows "Restart to update" in the status bar. An agent can ask for the same through the control channel.
2. **GitHub release**: an installed release sees a newer one and shows the button "Upgrade to <version>". The next section has the rules.

The two are never the same button. "Restart to update" is for a build of this computer, "Upgrade to" for a release, and no program has both: only a release looks at GitHub, and only a build has a `zig-out/bin` beside its `app/`.

## A release from GitHub

`src/update/release.cpp` looks, downloads and checks. `nextupdate.exe` installs.

| Question | Decision |
|----------|----------|
| Who looks | Only a program that the release workflow made. It builds with `-Dofficial=true`, which puts the resource `RELEASES` into the programs. A build of this computer has none: it sends no request and shows no button, whatever the setting says, and the setting says why. The folder does not count |
| Where | `https://api.github.com/repos/andrehrferreira/NextEditor/releases/latest`, without a login. GitHub never gives a draft or a pre-release there |
| When | At most once a day for all the windows (`release.json` in the settings), while a window is drawn. There is no timer of Windows. A look that did not reach GitHub is tried again after an hour. "Look for a New Release" looks at once |
| What it sends | The address, and `release-look` as the name of the client. No version, account, folder or number of this computer. GitHub sees the IP address, as with every request |
| What the person sees | A button in the status bar that stays, with the version. With the mouse over it: what is new and the size. Nothing is downloaded before the click |
| The click | Downloads, checks, closes the windows and opens them again in the new version, with everything as after "Restart Editor" |
| The setting | `updates.look`, on at first. Off sends nothing, and the button is not there |

### How it installs

| How this one was installed | What the click downloads | What puts it in place |
|----------------------------|--------------------------|-----------------------|
| With the MSI: `HKCU\Software\NextEditor\AppFolder` names this `app\` | The MSI | `nextupdate.exe`, from a copy in the settings, because the MSI changes the one in `app\`. It closes the windows, keeps a copy of `current\`, runs `msiexec /i` and opens the windows. So the version in the installed apps of Windows stays right |
| From the zip | The zip | `nextupdate.exe`, in the same way as a build of this computer: `current\` goes to `previous\` |

The MSI takes what `nextupdate.exe` left in `app\` with it. When Windows Installer fails, it puts the old version back itself. When the new one does not open, `nextupdate.exe` puts the copy back; the installed apps then name the new version until the next upgrade.

### Safety

- Only the person starts an upgrade, with the button or the command in the palette. The remote operation `command`, which agents, scripts and MCP use, refuses `app.upgrade` and says why. `app.restart` stays open to them.
- Only https, only the addresses of this repository, which are in the program and not in a setting. The answer gives only version, text, size and SHA-256; the address of a file is made here from the version.
- A download may go on only to `release-assets.githubusercontent.com` or `objects.githubusercontent.com`, where GitHub keeps the files, at most three times. Any other address ends it.
- At most 512 MB for a file, and 1 GB and 4096 files after unpacking. A file of another size than announced is refused.
- A version has to be three numbers and larger than the one that runs. The program inside of the zip has to say that version too. Windows Installer refuses an older one by itself.
- A name in the zip that leaves its folder, names a drive or that Windows would change is refused, and then nothing of it is written.
- Everything goes to `updates\` in the settings. From the check until the windows are open again, no other window cleans that folder or downloads into it. Half of a download is never used, and `app\` is not touched before every check passed.

### What the SHA-256 proves

Two are compared: the one that GitHub calculated when the file was uploaded (`digest` in its answer) and the one of `SHA256SUMS.txt`, which the workflow wrote.

| It proves | It does not prove |
|-----------|-------------------|
| The file came whole, and is the one that GitHub has | Who made it. Somebody with the right to write in the repository, or with a stolen account, can publish another file with a fitting SHA-256 and fitting sums |
| One file that was changed alone after the release, without the sums | That the program is harmless, or known to Windows. There is no certificate, by the decision of the owner |

GitHub has two things that give more. Neither is on:

- **[Immutable releases](https://docs.github.com/en/code-security/supply-chain-security/understanding-your-software-supply-chain/immutable-releases)**: a setting of the repository. After the publication nobody changes the files or the tag. It costs nothing and needs no code, so it is recommended before 0.9.0. A new, false release is still possible.
- **[Attestations](https://docs.github.com/en/actions/security-for-github-actions/using-artifact-attestations)**: the workflow signs which commit and which workflow made a file, and `gh attestation verify` checks it. That closes the case of a file uploaded by hand, but not of a changed workflow. The editor would have to check the chain of Sigstore itself, which is a part of its own.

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
- [x] An installed release sees a newer one, and a click brings the windows back in it. A build of this computer asks nobody.
- [ ] The same with two releases on GitHub, and with the MSI.
- [ ] An agent conversation asks for the restart and continues after it.
