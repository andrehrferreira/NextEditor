# The host: one process for all the windows

Not built yet. The reasons are in [0007](../decisions/0007-one-host-for-the-user.md).

## Goal

Something of the editor is alive while no window is: it knows what every window does, runs the [assistant](assistant.md) and the [AI services](ai-services.md), and tells whoever listens what happened.

## Life

| Moment | What happens |
|--------|--------------|
| A window opens | It asks the pipe of the host. Nobody answers: it copies `nexthost.exe` to `host/<build>/` in the user profile and starts it from there, outside of its own job, as `StartApart` does |
| Two windows start it at once | The pipe can be made only once (`FILE_FLAG_FIRST_PIPE_INSTANCE`). The second host ends at once |
| Nothing needs it | It ends after 1 minute without windows, jobs and bar. With the assistant on, the bar needs it, so it stays |
| It falls | The first window that notices starts it again, and it reads its files. After 3 falls in 5 minutes nobody starts it, and the status bar says so. The editor works without it |
| A window has a newer build | The window calls `replace`. The host takes no new work, waits up to 2 minutes for requests that cannot be asked again, writes its files, starts the new one and ends |
| The new build does not answer in 5 s | The window starts the copy of before, which stays in its folder until another one works |
| `nextupdate.exe` swaps the editor | Nothing here is in its way: no program runs from the folder of the editor, except the bar, which closes with the windows and is opened again by the host |
| The person signs in to Windows | The host starts, when the assistant and `host.with-windows` are on: a value in `HKCU\...\Run`, and no scheduled task |

A frame of the window never waits for the host. `HostLink` works on a thread of its own.

## Files

In the user profile, in `host/` beside the sessions. Written to a new file and then renamed.

| File | Has |
|------|-----|
| `<build>/` | The programs in use, and the ones of before |
| `state.json` | Windows and events of the last hour |
| `assistant/` | [assistant](assistant.md) |
| `services/` | [ai-services](ai-services.md) |
| `log.txt` | What it did. Never a parameter of a request, so never a key, a prompt or a word of the person |

## Who may ask for what

The host takes who asks from Windows (process of the pipe, and its program), and not from what the message says.

| Role | Who | May |
|------|-----|-----|
| `window`, `bar` | `nexteditor.exe` of a build that the host knows, not hidden and not played by steps | Everything |
| `voice` | `nextvoice.exe` that the host started | Tell what was heard |
| `assistant` | The MCP server that the host started for the assistant | The tools of the assistant |
| `agent` | Any other program of the user | The tools of the services, and `status` |

Only a `bar` and the `voice` bring words of the person, and only a `bar` or a `window` answers a question, confirms or touches a key. `window_input` is refused for the bar, as it is for the panel of the agent.

## Pipe

`\\.\pipe\NextHost-<id>`, where the id is the first 16 letters of the SHA-256 of the whole path of the user profile folder in use, in lower case and with `/`. Another folder of settings has another host, so a test never meets the one of the person. Only the user of Windows opens it.

```json
{"method": "status", "client": "Window", "from": {"folder": "C:/Work/Game", "session": "0c1f…"}, "parameters": {}}
{"result": {"protocol": 1, "build": "20261227-1812", "windows": 2, "jobs": 1, "assistant": "listening"}}
{"error": "There is no operation statsu"}
```

`from` is what the program says of itself, only for counting and for the text on the screen. It gives no right.

## Messages of the base

| Operation | Who | Parameters → answer |
|-----------|-----|---------------------|
| `hello` | window, bar, voice | `{"build": "20261227-1812", "protocol": 1, "folder": "C:/Work/Game", "project": "Game"}` → `{"protocol": 1, "build": "20261227-1700", "isOlder": true}` |
| `report` | window | The whole state of the window, sent when it changes and at most once a second. See below → `{}` |
| `bye` | window | `{"why": "closed"}`, or `restart`, `update`. A window that ends without it crashed → `{}` |
| `windows` | all | `{}` → `{"windows": [...]}`, each one as its last `report` |
| `events` | window, bar, voice, assistant | `{"after": 41, "seconds": 30}` → `{"last": 43, "events": [...]}`. It answers at once when there is something, and otherwise waits. Nobody polls |
| `describe` | all | `{}` → the operations that this role may use as tools, in the form of `nexteditor --operations` |
| `replace` | window | `{"program": "C:/…/nexthost.exe"}` → `{}` |

```json
{"method": "report", "parameters": {
  "folder": "C:/Work/Game", "project": "Game", "process": 4120, "inFront": true,
  "conversations": [{
    "session": "0c1f…", "title": "Fix the tests", "account": "work", "model": "opus", "state": "waits for the person",
    "active": true, "since": 1798394000, "tokens": {"input": 81000, "cache": 2400000, "output": 9100}, "context": 164000,
    "agents": [{"task": "r3: tests", "model": "sonnet", "seconds": 310}],
    "question": {"id": "toolu_01…", "kind": "permission", "title": "Run git push?", "detail": "git push origin main", "choices": ["Yes", "No"], "isRisky": true}
  }]}}
```

The states are those of [messages between windows](messages-between-windows.md). `question` is there only while one is open; `kind` is `permission`, `plan` or `choice`. `isRisky` is true for every permission except the ones that the window knows to be harmless, such as reading a file of the folder.

An event:

```json
{"number": 43, "time": 1798394122, "kind": "turn.ended", "folder": "C:/Work/Game", "project": "Game", "session": "0c1f…", "title": "Fix the tests", "text": "All 41 tests pass."}
```

| Kind | Made by the host when |
|------|-----------------------|
| `window.opened`, `window.closed`, `window.crashed` | `hello`, `bye`, or the process ended without it |
| `turn.ended`, `turn.failed` | A conversation leaves `working`. `text` is the start of the answer, 300 letters |
| `person.needed` | A `question` appears |
| `person.answered` | It goes away, by whatever way |
| `account.limit` | A state goes to "stopped at the limit of the account" |
| `job.ended`, `job.failed`, `service.changed`, `service.empty` | From the services |
| `order.waits`, `order.sent`, `reply`, `say`, `voice` | From the assistant |

An unknown kind is ignored, so a new one needs no new protocol.

## The host asks a window

Through the pipe that each window already has, `NextEditor-<process>`, with internal operations that take only a request of `nexthost.exe`:

| Operation | Parameters → answer |
|-----------|---------------------|
| `take_order` | `{"session": "0c1f…", "words": [{"text": "manda fazer o push", "source": "voice", "isConfirmed": true}], "note": "He means the branch of the tests."}` → `{"delivered": true, "state": "working"}` |
| `answer_question` | `{"session": "0c1f…", "id": "toolu_01…", "choice": 0}` → `{}`. An error when that question is not the open one any more |
| `last_answer` | `{"session": "0c1f…", "letters": 4000}` → `{"text": "…", "time": 1798394122}` |
| `come_forward` | `{"session": "0c1f…"}` → `{}` |

## A part of the host

The assistant and the services are parts with this interface, and the base knows nothing else of them. It is the first file that the base writes.

```cpp
/// What a part gives to the host. All of it runs on the thread of the host and never waits.
class HostPart {
public:
    virtual ~HostPart() = default;
    virtual std::vector<HostOperation> Operations() = 0;
    virtual void Open(HostBase& host) = 0;
    /// Called when something arrived, and at least once a second.
    virtual void Update(HostBase& host) = 0;
    virtual void TakeEvent(HostBase&, const HostEvent&) {}
    /// The host waits for this before it lets itself be replaced or ends.
    virtual bool IsBusy() const { return false; }
};

/// What the host gives to a part.
class HostBase {
public:
    virtual void Publish(HostEvent event) = 0;
    /// The windows as they last reported.
    virtual const std::vector<HostWindow>& Windows() const = 0;
    /// Asks a window on another thread. `reply` runs in an Update.
    virtual void AskWindow(unsigned long process, std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply) = 0;
    /// Folder of the files of this part.
    virtual std::filesystem::path Store(std::string_view part) const = 0;
    virtual double Setting(std::string_view name) const = 0;
    virtual std::string SettingText(std::string_view name) const = 0;
    virtual void Log(LogLevel level, std::string_view part, const std::string& text) = 0;
    /// Wakes the thread of the host. Any thread can call it.
    virtual void Wake() = 0;
};
```

`HostOperation` is `RemoteOperation` with a `HostCall` in the place of the `App`: parameters, role, process, `from`, and the same `notes`, `take` and `seconds`, so an operation that waits is written as in `src/remote/`.

## Tools for the agents

`python/nexteditor_mcp.py` asks the host for `describe` and adds what it finds to its tools. A new operation of a part needs no change in Python. Without a host, those tools are not in the list.

## Keepers

`nexthost.exe --keep <id>` starts one program and holds its input and output. The window talks to it in the place of the program, through `\\.\pipe\NextKeep-<id>`. The id is 32 letters that the window makes up, and remembers with the conversation.

Both sides send lines that begin with a word. A line of the program goes as it is, so it can have anything but the end of a line.

| The window says | |
|-----------------|---|
| `start {…}` | Program, arguments, folder and variables, as `ChildProcess::Start`, and the ceiling of the agents. This window is attached then |
| `attach 120` | Give me the lines after this number, and what comes. The window that had the program gets `taken`, and nothing more |
| `send <text>` | A line for the program. `last <text>` is one without an end, and closes the input |
| `have 120` | The session has the lines up to this one, so they are not kept any more |
| `end` | The program and its children end |

| The keeper says | |
|-----------------|---|
| `attached {"process": 4120, "first": 121, "last": 340, "takesInput": true}` | `first` is more than what was asked for when a session said that it has the lines before it |
| `line 121 <text>` | |
| `ended 0` | After the last line. The keeper ends when the window that was told has said `have` for every line, and otherwise stays for a window that comes later |
| `taken`, `refused <why>`, `failed <why>` | Another window has it, no to a message, and a program that did not start |

- Only the window that is attached speaks to the program or ends it. What was on its way from the one before is refused.
- Only a window of the editor is let in, by what Windows says of its process, as in the host ([who may ask for what](#who-may-ask-for-what)). Another user cannot open the pipe.
- The lines are in `host/keep/<id>.lines` until a window has them. Windows deletes that file with the keeper, however it ends.
- The variables can have secrets. They go through the pipe, and never into a file, a command line or the log.
- The keeper starts only a program that is named with its whole path and is not in the folder of the project. The folder of the person does not count as a project.
- A job of Windows ends the program and its children when the keeper ends. It is inside of the one with the [ceiling of the agents](agent-ceiling.md), and the keeper is not. The keeper holds that ceiling open while no window is there.
- Without a window for `keep.hours` the program gets no more input, so it ends after its answer. After as long again it is ended. A window that comes back between the two gets the lines, and `takesInput` is false.
- A keeper costs no tokens. It says nothing to Claude, and a window that attaches sends nothing either: the program is the same one, so the conversation and its cache go on.
- It runs from the copy of the host in `host/<build>/`, so an update never waits for it. `HostLink` takes an old build away only when no keeper runs from it.
- `src/platform/kept_process.*` is the window's side, with the interface of `ChildProcess`. Its end is `Kill`, as there. A restart calls `Leave`, and a window that falls calls nothing: then the program goes on.

Not built yet:

- No window uses a keeper so far: the conversations come first, then the terminals. The settings `keep.programs` and `keep.hours` come with them.
- A question of permission that nobody answered is among those lines, so it comes back on the screen.
- `size`, and a terminal that gives back its last 1 MB as it came, and then takes the size again, so that the program draws itself. **To be tried** with a program of the whole screen.
- What a program got at its start does not change, so nothing in it may name a window: the MCP server gets the folder and finds the window of now, and the SSH passphrases move from the window to the host ([ssh-keys](ssh-keys.md)).
- The person closes a window: its programs end, as today. The window restarts or crashes: they go on.

## Settings

| Setting | Default | |
|---------|---------|---|
| `host.enabled` | off until it is proven | Off: no host, no assistant, no services |
| `host.with-windows` | on | Start when the person signs in to Windows. It counts only with the assistant on |
| `keep.programs` | off until it is proven | AI programs and shells go in keepers |
| `keep.hours` | 2 | Without a window |

## Tests

- `--store <folder>` gives a host of its own, `--owner <process>` ends it with the test, `--hidden` is for the bar, `--break <file>` breaks it for real when that file is there, to look at its report. A hidden editor starts a host only when it has `--settings`, with itself as the owner.
- A part is tested through the pipe by `tests/test_host.py` and one file for each part. `tests/fake_claude.py` stands for Claude, `tests/fake_services.py` for the services, and a file of sound for the microphone.
- Nothing of a test looks for the folder of the person, so without `--store` a hidden program refuses to start.

## Who writes which files

| Part | Files of its own | Files shared, with one owner |
|------|------------------|------------------------------|
| **Base** | `src/nexthost/` (only the files at its root), `src/remote/host_link.*`, `src/remote/host_operations.cpp`, `tests/test_host.py` | `build.zig`, `settings/`, `src/remote/channel.*`, `src/remote/operations.cpp`, `src/app/main.cpp`, `src/update/`, `python/nexteditor_mcp.py`, status bar |
| **Assistant** | `src/nexthost/assistant/`, `src/bar/`, `src/nextvoice/`, `src/remote/order_operations.cpp`, `tests/test_assistant.py` | `src/agent/conversation.*`, `src/agent/timeline.*` for the message of the person that came through the assistant |
| **Services** | `src/nexthost/services/`, `src/services_page/`, `src/platform/web_send.*`, `tests/test_services.py`, `tests/fake_services.py` | — |
| **Model by task** | `src/nexthost/services/work_*`, `src/spending_page/`, `tests/test_spending.py` | — |
| **Keepers** | `src/nexthost/keep/`, `src/platform/kept_process.*`, `tests/test_keep.py` | `src/agent/claude_link.*`, `src/terminal/`, `src/git/ssh_vault.*`, `python/nexteditor.py` |

A part that needs a line in a shared file asks its owner. The names `Host` (`src/platform/host.h`) and `Assistant` (`src/agent/assistant.h`) are taken: the new ones are `HostServer` and `Jarvis`.

The base is first to commit, with `src/nexthost/part.h`, the pipe, `hello`, `status` and `describe`, the build and all the settings of these four specs. Until then the assistant works on the bar with a state from a file and on the talk with `tests/fake_claude.py`, and the services on the adapters, which are functions without a network.

## Done when

- [ ] Two windows open and one host runs. One closes, then the other, and the host ends.
- [ ] The host is killed, and comes back by itself without a window stopping for a frame.
- [ ] An update swaps the editor while the host runs, and the new host takes the place of the old one.
- [ ] A build of the host that ends at once is left, and the one before serves again.
- [ ] An answer in progress goes on after the window is killed and opened again.
