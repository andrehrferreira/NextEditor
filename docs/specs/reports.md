# Reports of crashes and hangs

## Goal

When a window of the editor breaks, stops answering or is ended, or when the whole computer goes off, there is a file that says what was happening. Nothing is sent, and the editor ends no program because of it.

## What the person sees

| Where | What |
|-------|------|
| Notice at the next start | What happened, where, and **Open the report**. Comes once, for a crash, for a window that hung until something ended it, and for a computer that went off |
| Message | "The window did not answer for 14 s", when a window came back by itself |
| Command **Show the Reports** | Opens the folder. A window that another program ended has a report there and a line in the log, and no notice |
| Tool `reports` for the agents | The list, and with a name the text of one report |

## Files

In `%APPDATA%\NextEditor\reports`, or `reports` in the folder of `--settings`:

| File | What |
|------|------|
| `logs/editor_<date>_<process>.log` | What the window did. The newest ones stay, as many as `reports.kept-logs` says |
| `recorder/window_<date>_<process>.txt` | One for each open window, deleted when it closes |
| `crashes/<date>_<process>/crash.txt` | The report |
| `crashes/<date>_<process>/crash.dmp` | For a debugger. Only when a window broke or did not answer |
| `crashes/<date>_<process>/editor.log`, `recorder_<process>.txt` | Copies of the log and of the recorder |

## The recorder

- The file has 2 MB, taken at the start, and the newest lines take the place of the oldest. Each line is on the disk before the next one.
- Each 5 seconds: processor and memory of the computer, what the agents use, and the programs that work most or have most memory, by name.
- For each command that an agent starts: its line without the secrets, its process, and later its code and time. What was asked of an agent is never written.
- While agents work, once a minute for all the windows together: how long `cmd.exe` and Git Bash take to start and end. They run outside of the fence of the agents, and the editor ends its own try after 20 seconds.
- A window without a store, such as a check of the editor or one that an agent opened hidden, has no recorder and does not look back: the others that run beside it are not its own.
- It also says when a line came late, when the disk took more than a second, and when the computer slept.

## A window that hangs

A thread of its own looks each half second if the window drew. After 20 looks without a frame it asks the window for an answer, because a dialog of Windows and a minimized window draw nothing and still answer. That is 10 seconds, and up to 2 more. It counts looks and not the time, so a computer that slept is not a window that hangs.

Then another process of the editor writes the report: the calls of each thread, the programs that run, the end of the log and the recorder. The window is stopped only for the moment in which each thread is read, and goes on. A window gets at most 3 of these reports. The recorder is read a second time at the end, because the line that says that the window hangs can come after the report began.

## The look back

When a window opens, a thread looks for recorders whose window is gone, and joins them with the log of Windows from one hour before:

| What Windows says after the last line | Report |
|---------------------------------------|--------|
| Kernel-Power 41, EventLog 6008 or an error of Windows itself | The computer went off. One report for all the windows |
| EventLog 6006 or Winlogon 7002 | None: Windows was shut down |
| Application Error or Application Hang with the process of the window | The editor broke |
| Nothing | Something ended the process |

The events that are read: 41, 42, 107 and 109 of Kernel-Power, 6006 and 6008 of EventLog, 1074 of User32, 7002 of Winlogon, those of the error reports of Windows, errors and warnings of the drivers of the screen (such as nvlddmkm) and of the disk, of the hardware and of missing memory, and the errors of programs.

The report has **Facts**, which are copied, and **Guesses**, which are not proven. A computer that hangs until somebody holds its button, one without power and one that turns itself off look the same.

## What is kept

The 20 newest reports, and at most 200 MB. The newest one always stays. The cleaning deletes only a folder

- directly in `crashes`, with a name of exactly the form `2026-01-31_10-20-30_1234`,
- that has nothing but files with the names above,
- and that is not a link, nor has one in it. When `crashes` or `reports` is a link, nothing is deleted.

## Privacy

- `HideSecrets` puts `***` in the place of what looks like a password, a token or a key, in each line of the log, of the recorder and of a report.
- It cannot know a password that stands alone, such as in `login anna blue42`. The names of folders and files, the lines of the commands and, in the events of Windows, the names of the user and the computer stay.
- The dump is of the kind that has the calls of each thread and the list of the modules, without the values between them (`MiniDumpFilterMemory`). It does not have the memory of the editor, so there is no text of a file in it. A register can still have up to 16 bytes of a text that was being worked on.
- The tool `reports` gives the text to the agent that asks, and so to its AI service.

## Limits

- A recorder that cannot write, because the disk stands still, has no lines of that time.
- The calls are of the moment in which the other process reads them, one second or some after the 10. A window that came back in between shows what it did then.
- A window that hangs while it closes, or before it draws the first time, gets no report.
- The recorder has the commands of the agents, and not what is typed in the terminal.
- A window that was ended hours before the computer went off, with no window opened between them, is told as one that was open then. The report has both times.

## Checks

`python scripts/test.py reports`. A text stands for the log of Windows (`--windows-log`), and the only thing that hangs is a hidden window of the test.
