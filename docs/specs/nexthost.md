# The host: one process for all the windows

Built in part: the base (the pipe, its messages, its life and `replace`), the first AI services and the keepers. Of the [assistant](assistant.md) the bar is built. Its talk and its voice are not, so `take_order` is not either. The reasons are in [0007](../decisions/0007-one-host-for-the-user.md).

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
| The bar falls | The host opens it again, hidden or shown as it was and without the keyboard. After 3 falls in 5 minutes it stays closed until `show_bar` or a change of the settings; `status` has it in `bar` |
| The host falls while no window is open | The bar starts it again, as a window does |
| `nextupdate.exe` swaps the editor | Nothing here is in its way: no program runs from the folder of the editor, except the bar, which closes with the windows and is opened again by the host |
| The person signs in to Windows | The host starts, when the assistant and `host.with-windows` are on: a value in `HKCU\...\Run`, and no scheduled task |

A frame of the window never waits for the host. `HostLink` works on a thread of its own.

The status bar of each window shows the host: **Host starts**, **Host** or, with the assistant on, **Assistant**, which puts the bar on the screen, and **Host stopped**, which starts it again. With `host.enabled` off there is nothing.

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
| `assistant` | The Claude Code that the host started for the talk, and its MCP server (`nexteditor_mcp.py --host-only`) | The tools of the assistant, `windows` and `services`. Nothing that spends money |
| `agent` | Any other program of the user | The tools of the services, and `status` |

Only a `bar` and the `voice` bring words of the person, and only a `bar` or a `window` answers a question, confirms or touches a key. The page of the [phone](phone.md) does both too, through the part of the host that looks at who it is. `window_input` is refused for the bar, as it is for the panel of the agent.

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
  "accounts": [{"name": "work", "folder": "D:/Accounts/work", "isUsed": true}],
  "conversations": [{
    "session": "0c1f…", "title": "Fix the tests", "account": "work", "model": "opus", "state": "waits for the person",
    "active": true, "since": 1798394000, "tokens": {"input": 81000, "cache": 2400000, "output": 9100}, "context": 164000,
    "agents": [{"task": "r3: tests", "model": "sonnet", "seconds": 310}],
    "question": {"id": "toolu_01…", "kind": "permission", "title": "Run git push?", "detail": "git push origin main", "choices": ["Yes", "No"], "isRisky": true}
  }]}}
```

The states are those of [messages between windows](messages-between-windows.md). `question` is there only while one is open; `kind` is `permission`, `plan` or `choice`. `isRisky` is true for every permission except the ones that the window knows to be harmless, such as reading a file of the folder.

`accounts` are those of Claude that are logged in, for the talk of the [assistant](assistant.md); an empty `folder` is the login that Claude Code uses by itself. The host takes them out of the report before it keeps it: `windows` never shows them, and `state.json` and the log never have them.

The messages of the assistant:

| Operation | Who | Parameters → answer |
|-----------|-----|---------------------|
| `bar_state` | bar | `{"after": 12}` → the state of the bar and its `version`. Waits until it is another one |
| `show_bar` | window, bar | `{}` → `{"process": 4120}` |
| `hide_bar`, `open_window` | bar | `{}`, or `{"process": 4120, "session": "0c1f…"}` → `{}` |
| `say` | bar | `{"text": "..."}` → `{}`. The words of the person, kept as they came |
| `confirm`, `cancel` | bar | `{"id": "order-1"}` → `{}`. Only for the order that is on the bar |
| `last_answer`, `show`, `news`, `tell`, `remember`, `forget` | assistant | Its tools, see [assistant](assistant.md#tools-of-the-assistant) |

`status` has `talk`: `{"isOpen", "answers", "model", "account", "tokens": {"input", "cache", "output"}}`.

An event:

```json
{"number": 43, "time": 1798394122, "kind": "turn.ended", "folder": "C:/Work/Game", "project": "Game", "session": "0c1f…", "title": "Fix the tests", "text": "All 41 tests pass."}
```

| Kind | Made by the host when |
|------|-----------------------|
| `window.opened`, `window.closed`, `window.crashed` | `hello`, `bye`, or the process ended without it |
| `turn.ended`, `turn.failed` | A conversation leaves `working`. `text` is the start of the answer, 300 letters, and `seconds` how long it worked |
| `person.needed` | A `question` appears |
| `person.answered` | It goes away, by whatever way |
| `account.limit` | A state goes to "stopped at the limit of the account" |
| `job.ended`, `job.failed`, `service.changed`, `service.empty` | From the services |
| `ci.failed`, `ci.passed` | The runs of GitHub after a push ended, while the assistant watches them. `text` has the names of those that failed |
| `order.waits`, `order.sent`, `reply`, `say`, `voice` | From the assistant |

An unknown kind is ignored, so a new one needs no new protocol.

## The host asks a window

Through the pipe that each window already has, `NextEditor-<process>`, with internal operations that take only a request of `nexthost.exe`:

| Operation | Parameters → answer |
|-----------|---------------------|
| `take_order` | `{"session": "0c1f…", "sentences": [{"number": 3, "text": "manda fazer o push", "by": "typed", "time": 1798394122}], "note": "He means the branch of the tests.", "isConfirmed": true}` → `{}`. Not built in the window yet |
| `answer_question` | `{"session": "0c1f…", "id": "toolu_01…", "choice": 0}` → `{}`. An error when that question is not the open one any more |
| `last_answer` | `{"session": "0c1f…", "letters": 4000}` → `{"text": "…", "time": 1798394122}` |
| `come_forward` | `{"session": "0c1f…"}` → `{}` |
| `conversation`, `step` | What a conversation says and does, and one use of a tool, for the [phone](phone.md#requests) |
| `service_press` | `{"press": "9f3a…"}` → `{"isPressed": true}`, once for each press of the person. See [the import of keys](ai-services.md#import-from-env-files) |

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

### The network of a team

`src/nexthost/team/` is a part too: it keeps the key, the list and the code of the network, and talks with `nextlink.exe`, which is copied beside the host. `team.enabled` turns it on. With `team.stays` it keeps the host when no window is open, and starts it with Windows. A newer host still takes its place; only a change that waits for its answer holds that up. For checks: `--nextlink <program>` and `--team-relay <address>`, the relay on this computer. See [team-network](team-network.md#what-the-host-does-built).

## Tools for the agents

`python/nexteditor_mcp.py` asks the host for `describe` and adds what it finds to its tools. A new operation of a part needs no change in Python. Without a host, those tools are not in the list.

## Keepers

`nexthost.exe --keep <id>` starts one program and holds its input and output. The window talks to it in the place of the program, through `\\.\pipe\NextKeep-<id>`. The id is 32 letters that the window makes up, and remembers with the conversation.

Both sides send lines that begin with a word. A line of the program goes as it is, so it can have anything but the end of a line.

| The window says | |
|-----------------|---|
| `start {…}` | Program, arguments, folder and variables, as `ChildProcess::Start`, the secret for the questions of ssh, and the ceiling of the agents. This window is attached then |
| `attach 120` | Give me the lines after this number, and what comes. The window that had the program gets `taken`, and nothing more |
| `send <text>` | A line for the program. `last <text>` is one without an end, and closes the input |
| `have 120` | The session has the lines up to this one, so they are not kept any more |
| `end` | The program and its children end |
| `asks 5120 <secret>` | Is this the secret of your program, and is process 5120 one that it started? Any window of the editor may ask it |

| The keeper says | |
|-----------------|---|
| `attached {"process": 4120, "first": 121, "last": 340, "takesInput": true}` | `first` is more than what was asked for when a session said that it has the lines before it |
| `line 121 <text>` | |
| `ended 0` | After the last line. The keeper ends when the window that was told has said `have` for every line, and otherwise stays for a window that comes later |
| `asks yes`, `asks no` | |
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
- `src/platform/kept_process.*` is the window's side, with the interface of `ChildProcess`. Its end is `Kill`, as there. A restart and a change of build call `Leave` (`Host::reopens`, `Assistant::Leave`), but only when the file has the conversation with its keeper, and a window that falls calls nothing: then the program goes on. When the person closes the window or the tab, its programs end.

A terminal (`PseudoConsole` in the keeper, `KeptTerminal` in the window, with its interface):

- `start` has `"terminal": {"columns": 80, "rows": 25}` too. The window says `type <bytes>` and `size 90 30` in the place of `send`, `last` and `have`, and the keeper says `bytes <bytes>` in the place of `line`. In these bytes `\n` stands for an end of line and `\\` for a `\`.
- The keeper has the last 1 MB of the output as it came, only in memory and never in a file. `attach 0` gives all of it, then what comes. A window that is attached and does not read holds the program up, as a terminal does, and loses nothing. Without a window the program never waits.
- When more than that was said, the first byte is not in the middle of a letter or of a sequence. `modes` in the answer turns on again what the program turned on before it, such as the screen of its own and the marks around a paste.
- `columns` and `rows` in the answer are the size that it had. After each `size`, also the same one, the console of Windows draws the whole screen again (measured on Windows 11 26300, with a program of the whole screen).
- `KeptTerminal::WasBefore` says that what was read is from before this window. The questions of the terminal in it are not answered again, because the program would take the answer as typed.
- Without a window a terminal takes input until the end, because a shell has no answer to end after. It is ended after twice `keep.hours`, and leaves the same mark.
- The program and its children end with the keeper. No ceiling holds them, as in the terminals of today. At most 64 MB of input wait for a program that does not read, and more is refused.

The terminals of the panel, with `keep.programs` on (`ShellConsole`, `src/terminal/draw_terminal.cpp`):

- The session of the folder names the keeper of each terminal, with the process and the start of the window. A restart and a new build let go of them (`EndTerminals`), but only when the file was written. The person closes the terminal or the window: its program ends.
- The next window begins with an empty screen of the size of then, reads what the keeper has, gives no answers to it, and then tells the size, always, so that a program of the whole screen draws itself again. Until that, the session keeps the lines of before.
- When the keeper is gone, a new shell starts in the folder of then under the lines of before, and a line in the terminal says why.
- Two windows that open at the same moment do not both take the programs: the first that asks has them until it ends (`IsWithAnother`, a name in Windows for each keeper).
- A keeper lets in only the editor at the path that started it. An editor at another place gets a new shell. The notice in the terminal says that the old program still runs, and its button **End what still runs** ends it.
- A second window with the same folder starts shells of its own. It keeps the terminals of the first in the file (`others`) while a keeper has them, so the window that comes after the first finds them.
- A program that the keeper refuses starts without one, with what was typed meanwhile. Only the log says so.
- It costs no tokens: nothing is said to a conversation.

The chat, with `keep.programs` on (`Conversation::TakeProcess` and `ComeBack`):

- The conversation is saved with its keeper and with the number of the last line when it was at rest: no answer, question, agent or message that waits. `have` is said only when that is in the file.
- A window that opens again attaches after that line, and reads what works, what waits and what is asked out of the lines. A question of permission that nobody answered is among them, so it comes back. The requests that were answered since the rest are saved, so none is answered twice. An answer of the person is saved at once and not with the next look of each second, because a window that fell before that would let the next one ask it again.
- The file of Claude Code can have the same turn already, so the screen is cut where the lines begin. Messages that Claude Code did not read are saved with their ids, so none is lost or sent twice.
- A window that comes back waits for its keeper as long as that is there, also when the computer is too busy for it to answer, and draws meanwhile (`IsAwaited`). The panel says that it waits, and for how long. The wait has three ends: the keeper answers; it is gone or refuses the window, and a new process goes on as below; or the person stops it, which ends the program, and the next message starts a new one. A keeper that does not answer in 250 ms when the window lets go of it is ended itself, and its program with it, also when it was held before it made the next place in its pipe: then the window finds its process by the name of the keeper in the line that started it. Only a program that another window has stays (`NextEditor-uses-<id>`, a sign of Windows that each window holds for what it has), and one that Windows does not let it end. The panel says so, and the next message ends that program first or is not sent. A change of account is done after the first answer, and a change of the agent is refused until then. Waiting costs no tokens.
- When the keeper is gone, or the program did not begin yet, a new process goes on, which reads the conversation again and costs tokens. While the window that saved it still runs, a second one with the same folder leaves the program to it, and keeps what the file says of it for the next window. It knows that window by its process and the moment in which that started, because another window can get the same number later. A message that the person writes in the second one goes to a copy of the conversation.
- A program that takes no input any more ends after its answer, and what the person writes meanwhile goes to a new one.
- When a program ended because it was alone for too long, its keeper leaves an empty file, `host/keep/<id>.alone`. The next window then does not go on by itself, because that would read the whole conversation again and pay for it: it shows where the conversation stopped, says why, and waits for the next message. When the keeper fell, or there was none, the window goes on after a restart or a crash as it always did.
- What a program got at its start stays as it was, so its window is found by the conversation. `NEXTEDITOR` is the number of the window that started it, which another window can get later, and `NEXTEDITOR_SESSION` is the conversation that it was started with. `status` lists those of its window in `keeps`. `nexteditor.connect()` takes only a window that has the conversation, never one because of its folder or its number, and otherwise says that there is none and nothing about the others. A script that names a folder itself gets that one, as before.
- The MCP server gets the window in the same way. When it closed between two calls, the next call goes to the window of now. Without one, a call waits up to 20 s for it, and the calls after that do not wait until there was a window again. A call that was cut in the middle may have been done, so it is not repeated: the answer says to look first. `keeps` is taken out of what a tool or a script gets, so it costs no tokens.
- git with a passphrase in a program that went on asks the window that has the program now, at an address with the name of the keeper, as [ssh-keys](ssh-keys.md#a-program-that-goes-on-after-a-restart) says. It works in a terminal and in the Bash of an agent, also without the host, and costs no tokens.
- The [guard](agent-ceiling.md) knows a program by its Claude Code and by who started that, which is the keeper, so the next window tells the conversation what was ended. That it was told is on the board of all the windows, so it pays for those words once. Its agents are told for 10 minutes, and again after a restart in that time. The board goes away with the last window, and nothing watches while there is none.

Not built yet:

- `NEXTEDITOR` in a shell that went on is the number of the window that started it, so a script there does not find the window of now by itself. It can name the folder.
- A conversation with a model of another company has no keeper, because its way to the model goes through the window.
- The person closes a window: its programs end, as today. The window restarts or crashes: they go on.

### Kimi, Grok and Codex in a keeper (not built)

Today they end with the window, and the next one starts them again with `session/load` or `thread/resume`. What follows was read in the code. What is marked with (?) was not tried with the true programs.

- **Where they start:** `AcpLink::Start` and `CodexLink::Start`, both with `ChildProcess::Start`. They speak in lines, so the keeper needs no change. Each link needs the choice between `ChildProcess` and `KeptProcess` that `ClaudeLink` has, and `Attach` and `Kept`. In `Conversation`, `KeeperFor` is asked only for Claude, `TakeProcess` always makes a link for Claude, and `Restore` returns before it for the others.
- **Said again after attaching:** nothing of the start. The program had `initialize` and has its session open, and a second one is probably refused (?). So the window has to save what it learned at the start: the id of the session or thread, the models and modes, the ids of the options for model, mode and effort, and the next number of a request, because one that is used twice gets the wrong answer.
- **The difference from Claude:** an answer in JSON-RPC has only the number of its request. The end of a turn in ACP is the answer to `session/prompt`, so the number of the open request has to be saved at once, with what it was for. Codex says `turn/completed` by itself, but the id of the turn, which Stop needs, comes in the answer to `turn/start`. Questions of permission are requests in the lines, so they come back as those of Claude, and the answered ones are saved.
- **The lines of before:** the file of Claude Code gives them, and these have none that the editor reads. Codex gives them with `thread/turns/list`, without tokens. ACP has only `session/load`, and it is not known if a program takes it for a session that it has open (?). Otherwise the editor keeps the lines itself.
- **The tools of the editor:** the server of ACP gets `NEXTEDITOR`, the number of the window. It needs a name that stays, as `NEXTEDITOR_SESSION`, and a new session has no id yet when the server is named, so the editor makes one up.
- **Size:** about 8 files (`acp_link`, `codex_link` and `conversation` with their headers, `agent_link.h`, `python/nexteditor_mcp.py`), and tests with `fake_acp.py` and `fake_codex.py`. Codex first, because it can give its lines and the end of its turn.
- **Risk:** a request whose answer nobody knows leaves the conversation at work for ever, and one sent twice is paid twice. After an update of one of these programs the old one goes on until its conversation ends. Attaching costs no tokens, and `session/load` in a new process, as today, reads the conversation again.

## Settings

| Setting | Default | |
|---------|---------|---|
| `host.enabled` | off until it is proven | Off: no host, no assistant, no services |
| `host.with-windows` | on | Start when the person signs in to Windows. It counts only with the assistant on |
| `keep.programs` | off until it is proven | Claude Code and the terminals go in keepers. It does not need `host.enabled` |
| `keep.hours` | 2 | Without a window |

## Tests

- `--store <folder>` gives a host of its own, `--owner <process>` ends it with the test, `--hidden` is for the bar, `--break <file>` breaks it for real when that file is there, to look at its report, `--claude <file>` stands for Claude Code in the talk (a check without it has none, and it is refused outside of a check), `--forge <script>` stands for `gh` in the same way, `--sign-in <key>` writes the start with Windows in a key of the registry of the check, under `Software\NextEditor checks\`. A hidden editor starts a host only when it has `--settings`, with itself as the owner.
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
