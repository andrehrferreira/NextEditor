# AI services: one place for the keys, the credit and the order

Built in part: the page, the keys, the order, the change when a credit ends, the jobs, and `generate_image` with the local router. The checklist of the task `phase4_ai-services` has what is missing, and the parts below that are not built say so. It is a part of the [host](nexthost.md), which has the messages and says who writes which files. Choosing the model for a task is in [model-by-task](model-by-task.md).

## Goal

A session in any project asks for an image, a 3D model, a voice, a sound or the opinion of another model. The host has the keys, knows the order of the person, uses the next service when a credit ends, and says so.

## Kinds of work

| Kind | Tool | Order to begin with |
|------|------|---------------------|
| `image` | `generate_image` | GPT, then Higgsfield |
| `model-3d` | `generate_3d` | Meshy, then Rodin through Higgsfield, then Tripo, then Hitem3D |
| `speech` | `generate_speech` | ElevenLabs |
| `sound` | `generate_sound` | ElevenLabs |
| `chat` | `ask_model` | The local router, then OpenRouter, then Kimi |
| `judge` | `judge` | Jev |

The person changes the order by dragging, and turns each line on or off, for the whole computer. A project can have its own order in its settings, with names of services and never with keys.

## What a session gets

Few tools, by what they make and not by who makes it. `generate_image`:

```json
{"prompt": "a wooden door, front view", "to": "assets/door.png", "size": "1024x1024", "count": 1, "from": ["assets/style.png"], "service": null}
```

```json
{"job": "j81", "state": "done", "files": ["assets/door.png"], "service": "GPT", "cost": "1 image of the plan", "note": ""}
{"job": "j82", "state": "working", "service": "Meshy", "seconds": 90, "note": "Ask with job(id). It goes on when you end"}
{"job": "j83", "state": "done", "files": ["assets/door.png"], "service": "Higgsfield", "note": "GPT has no credit until 18:00, so Higgsfield made it"}
```

| Tool | Does |
|------|------|
| `job(id, seconds)` | Waits up to 60 s and gives the state. Without an id: the jobs of the project in the last hour, for a session that lost the answer. `cancel` is not built |
| `services` | For each kind: the order and how each one is. No key, not even a part of one |

- An answer that takes more than 60 s gives a job. It goes on when the session or the window ends. The event `job.ended` or `job.failed` tells who listens; no window shows it yet, only the page.
- `services/jobs.json` has the jobs, written before each request goes out. What was asked for (the prompt) is in it only while it is made. The next host reads it:

| The host ended while | The next one |
|---|---|
| the service goes on with it, and gave it a name there | Asks how it is, and the file arrives |
| it waited for its turn, or to ask again | Goes on, with the pictures of the project read again |
| a request was out | It fails, with the reason: it may have been made and counted there, so it is not asked for again. The router answers only at the end, so a picture that it was making is lost |
| it had ended | Still has it, for an hour |

- `to` is inside of the folder of the project, and a file that exists is not written over. `from` too: a file of the project goes to the service, never one from elsewhere. Folders have to be trusted by the person, as in [messages](messages-between-windows.md).
- With `service` the session asks for one by name. If that one has no credit it is an error, and no other is used.
- A result of a service (text, name of a file, error) is text of others: the tools give it as data.

## When a credit ends

Every adapter turns the answer of its service into one of these. The host does the rest, the same for all.

| Answer | Means | What the host does |
|--------|-------|--------------------|
| `done` / `working` | | |
| `empty(until)` | The credit or the plan ended | Marks it, tells the person once (`service.empty`), goes to the next one |
| `slow(until)` | Limit of the moment | Waits and tries the same one, at most 3 times and 2 minutes. Never a reason to change |
| `refused` | The content or the parameters | Gives the reason. No other service gets it |
| `badKey` | The key is wrong or was taken back | Tells the person, goes to the next one |
| `broken` | No answer, or one that nobody knows | One more try when nothing was made there, and then the next one. If it may have been made: the error, without another try, so that nothing is paid twice |

- A mark goes away at `until`, when the balance says otherwise, or when the person says "try again". Without a time the host looks at the balance once an hour, and at one that has no balance with the next request.
- **By itself the host changes only from one service to another.** Changing between accounts of one service is a switch for each service, off to begin with, and not offered where the terms forbid it. Those of [Higgsfield, 1.5](https://higgsfield.ai/terms) forbid getting around the limits with more accounts.
- A change to a service that is paid by use, and not by a plan or a credit bought before, asks first. Not built: no service with an adapter is paid by use yet.

## What it costs, and when it asks

Not built: today nothing asks, and a session is held only by 10 pictures for a request and 10 jobs at the same time.

Each kind has: **never ask**, **ask above** a number of requests in an hour for each session, **always ask**. To begin with: 20 images, 5 of 3D, 30 of speech and sound, and always for a service that is paid by use. The question comes in the bar and in the window, and only the person answers it. Each job keeps the service, the kind, the project and the cost as the service tells it: credits are not turned into money, because the prices that were found do not agree.

## Keys

| | |
|---|---|
| Where | `services/keys.dat` in the user profile, encrypted by Windows for this user (`CryptProtectData`), readable only by them |
| In memory | Encrypted with `CryptProtectMemory`, open only while a request goes out |
| Who sees a value | The code that sends a request. An adapter writes `{key}` in the header, and the sender puts the value there, only for the addresses of that service |
| What comes back | Any value of a key in an answer, an error or a log becomes `[key]` |
| Typing one | In the page of the services, in a field like the one of the SSH passphrase. The window seals it for this user, and only then it goes through the pipe to the host. `window_input` and `screenshot` are refused meanwhile, also input that was already on its way, and an agent never uses this page |
| When something breaks | A window or a host that breaks or hangs clears the field first, and its report has no memory. `tests/test_services.py` looks for the key in every file of it |
| Moving to another computer | Not possible, by design: the keys are typed or imported again |

A service that logs in by its own program (`codex`, `higgsfield`) keeps its login, as in [0003](../decisions/0003-agent-providers.md). The host runs that program and never reads its files.

### Conversations with a model of OpenRouter

An experiment: Claude Code itself works, with its files, its terminal, its agents and the tools of the editor, but another model answers. It is made for the models of Anthropic, and OpenRouter [promises only those](https://openrouter.ai/docs/cookbook/coding-agents/claude-code-integration) there.

- **The person:** types the key in the page AI Services, and chooses the model in the account of a conversation: MiniMax M3, some others, or any name of [openrouter.ai/models](https://openrouter.ai/models). `[1m]` at the end of a name gives it room for a million tokens and not for 200 thousand.
- **What changes:** that conversation, and what new ones of the project begin with. The other open conversations stay with their account, and a limit of Claude never moves one here by itself.
- **The key is not in Claude Code**, because an agent can print its variables. `nexthost.exe --models <port>` runs for each window that needs it, with none of the rest of the host, so `host.enabled` can stay off. It listens on `127.0.0.1` only. Each conversation gets a random token that is good only there, only for messages and only for the model that the person chose; the token goes to it by its input and never by a command line. It puts the key in, sends to `https://openrouter.ai/api/` and nowhere else, and gives the answer on line by line, without the key if it comes back. It says to the window what the answer cost (`usage.cost`) and why one failed, and never what was said.
- **Who else can reach that port:** every program of this computer and every page of a browser. A request with an `Origin`, another `Host`, no token of an open conversation or another path is refused before its body is read. The start of a request has 10 seconds and 64 KB, a body 64 MB, and there are 64 requests at once. What an agent could add to be answered by something dearer (`models`, `fallbacks`, `provider`, `plugins`, a tool of OpenRouter and the like) is refused, and the body is written again, so that OpenRouter reads what was looked at.
- **The accounts of Claude stay as they are:** these conversations are in `.claude-openrouter`, a folder without a login. The variables of Claude Code that name an address, a login or a model are only the ones of this conversation.
- **Not there:** the review of pull requests, which needs an account of Claude, and how much a model thinks.
- **Not confirmed:** nothing was tried yet with a real key. There is no limit of money here: a command of an agent has the token too and can ask that model as often as it wants, so give the key a limit at OpenRouter. A program with the rights of the person can still open the file of the keys, as in every part of the services.

A second choice is the address of MiniMax itself, which speaks the same protocol. By guides of other people it is `https://api.minimax.io/anthropic`; its own documentation was not checked. It would need one more service with its key, and has only models of MiniMax.

### Import from .env files

Not built.

1. The person chooses folders in the page. The host reads the files `.env*` there, and no model takes part.
2. The page lists **names**: variable, file, service, and "the same key as" when two are equal. Only variables that the catalogue knows are listed. Of the rest it says how many there are.
3. Nothing is chosen where the name or the folder says production, server or deploy, or where files of a server use the variable.
4. The person chooses, and the host copies those. The files stay as they are, and the page says which projects can now do without them.

**What never enters:** keys that a server or a product in use needs, passwords of databases, tokens of git, of clouds and of clients. The catalogue does not know them, so there is no place for them.

## Programs of the developer that read a variable

Not built.

A script that has the real key can print it, and then a model reads it. So the host does not give keys to programs. It gives an **address**, in the second step:

`http://127.0.0.1:<port>/<service>/…` sends the request on to the service with the key. The program gets the address and a token that works only on this computer and for this project, as `OPENAI_BASE_URL` and `OPENAI_API_KEY`, in the terminals and agents that the editor starts. `/v1/chat/completions` and `/v1/images/generations` without a service follow the order of the person.

| Case | What happens |
|------|--------------|
| It lets the address be changed | Works without `.env` |
| The address is written in it | One line of it changes. Until then it keeps its `.env` |
| It runs on a server | Nothing changes. It has its own key there |

### A local router that is already in use

The author has a router (9router) with logins of several plans, and scripts that point to `http://localhost:20128/v1`. **It stays.** To the host it is one more service, `router`, for `chat` and `image`, with its own local key. Reasons: it works today, so it gives the first image and the first answer of another model without waiting for ten adapters; and doing the same inside the host would mean keeping the logins of those plans, which 0003 says no to. A script moves to the address of the host when somebody touches it, and the router goes when nothing uses it any more. Whether each plan allows a router was not verified.

## An adapter

One file for each service in `src/nexthost/services/`, with functions that do not touch the network, so they are tested with saved answers:

```cpp
struct Service {
    const char* id;                       // "meshy"
    const char* name;                     // "Meshy"
    std::vector<const char*> variables;   // "MESHY_API_KEY", for the import
    std::vector<const char*> addresses;   // "https://api.meshy.ai/": where its key may go
    std::vector<Kind> kinds;
    bool mayChangeAccount = true;         // the person can turn it on
    WebRequest (*begin)(const Work& work);
    WebRequest (*look)(const Job& job);   // null when the first answer is the result
    WebRequest (*balance)();              // null when there is none
    Outcome (*read)(const Job& job, const WebReply& reply);
};
```

`ProgramService` is the same with arguments of a program in the place of a request.

| Service | Login | Credit | Credit ended | Waits | State |
|---------|-------|--------|--------------|-------|-------|
| [OpenAI](https://developers.openai.com/api/docs/guides/image-generation), [errors](https://developers.openai.com/api/docs/guides/error-codes) | key | not documented | 429 with code `credit_balance_exhausted`, `*_spend_limit_exceeded` or `organization_usage_limit_exceeded` | no | written, not switched on |
| [Codex](https://learn.chatgpt.com/docs/app-server) | its program | `account/rateLimits/read` | `usageLimitExceeded` | — | how an image comes back: not confirmed |
| [Higgsfield](https://docs.higgsfield.ai) | its program, or a key pair with a separate balance | not documented | not confirmed | `status_url` | that it makes Rodin: not confirmed in its pages |
| [Meshy](https://docs.meshy.ai/en/api/text-to-3d), [tasks](https://docs.meshy.ai/en/api/v2/tasks), [errors](https://docs.meshy.ai/en/api/v2/errors) | key | [`/openapi/v2/balance`](https://docs.meshy.ai/en/api/v2/balance) | 402 | task | written, not switched on. Version 1 ends on 2027-03-15 |
| [Tripo](https://developers.tripo3d.com/en/docs/generation-text-to-model/standard), [tasks](https://developers.tripo3d.com/en/docs/task-query), [errors](https://developers.tripo3d.com/en/docs/error-handling) | key | [`/v3/account/balance`](https://developers.tripo3d.com/en/docs/account) | 403 with code 2010 | task | written, not switched on. A picture goes to [`/v3/files`](https://developers.tripo3d.com/en/docs/files) first |
| Hitem3D | key | | | | not researched |
| [ElevenLabs](https://elevenlabs.io/docs/api-reference/text-to-speech/convert), [sounds](https://elevenlabs.io/docs/api-reference/text-to-sound-effects/convert), [errors](https://elevenlabs.io/docs/eleven-api/resources/errors) | key | [`/v1/user/subscription`](https://elevenlabs.io/docs/api-reference/user/subscription/get) | 402 with `insufficient_credits`; 429 with `daily_generation_limit_reached` | no | written, not switched on |
| [OpenRouter](https://openrouter.ai/docs/api/reference/errors-and-debugging) | key | `/api/v1/credits` | 402; 403 with `openrouter_key_limit` | no | known |
| [Kimi](https://platform.kimi.ai/docs/api/balance) | key | `/v1/users/me/balance` | `exceeded_current_quota_error` | no | known |
| [xAI](https://docs.grok.com/developers/rest-api-reference/inference/images.md) | key | not documented | not confirmed | optional | known in part |
| Gemini, Rodin direct | key | not confirmed | not confirmed | | after the others |
| Jev | key | not confirmed | not confirmed | no | known in part |
| Router | local key, not required | its page | as the service behind it | no | built, from its public source; never tried with the real one |

"Written, not switched on" means that the file of the adapter is there and the catalogue does not use it yet, so its key cannot be typed and its tool is not offered.

A line that says "not confirmed" is tried by hand with the person before its adapter is written.

## The page

Command **AI Services**, a tab of the editor. A service is moved by dragging its row or with its arrow, and the model of each one can be typed. Import, credit, limits, cancel and the status bar are not there yet:

```
AI Services                                             [Import keys...]
Images                                      asks above 20 an hour  [change]
  1  GPT          ● ready        plan, 62% used
  2  Higgsfield   ○ no credit    since 14:10          [try again]
3D
  1  Meshy        ● ready        840 credits
  2  Tripo        ▲ key refused                       [change the key]
Being made
  j82  Meshy   door.glb   1 min 30 s                  [cancel]
```

A word with every mark, never only a colour. The status bar shows something only when it matters: a job in progress, or a kind of work without any service.

Messages of the page, only for a window: `services.list {"after", "seconds"}`, which waits for news, `services.order {"kind", "services"}`, `services.set {"service", "isOn", "models"}`, `services.key {"service", "sealed"}`, which forgets it without `sealed`, `services.retry {"service"}`. To come: `services.look {"folders"}` → names, `services.import {"ids"}`, `services.allow {"job", "isYes"}`.

## Done when

- [x] A session asks for an image and gets the file, and a test with a fake service shows each line of the table of answers.
- [x] The first service has no credit: the second makes it, the person is told once, and nothing is made twice.
- [ ] A job goes on when the host is killed in the middle. True for one that waits; one that goes on at a service is tested only without a network, until there is an adapter for such a service.
- [x] A test looks for the value of a key in every file, log, answer and command line that the editor wrote, and finds none.
- [ ] A script works through the address of the host, without a `.env`.
