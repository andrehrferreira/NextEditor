# AI services: one place for the keys, the credit and the order

Built in part: the page, the keys, their import from .env files, the order, the change when a credit ends, the jobs, the question before something is paid, the tools `generate_image`, `generate_3d`, `generate_speech` and `generate_sound` with OpenAI, Meshy, Tripo, ElevenLabs and the local router, `ask_model` with the local router, OpenRouter and Kimi, and `judge` with Jev. The services with a key were only tried with stand-ins on the same computer, never with a real one. The checklist of the task `phase4_ai-services` has what is missing, and the parts below that are not built say so. It is a part of the [host](nexthost.md), which has the messages and says who writes which files. Choosing the model for a task is in [model-by-task](model-by-task.md).

## Goal

A session in any project asks for an image, a 3D model, a voice, a sound or the opinion of another model. The host has the keys, knows the order of the person, uses the next service when a credit ends, and says so.

## Kinds of work

| Kind | Tool | Order to begin with |
|------|------|---------------------|
| `image` | `generate_image` | GPT, then Higgsfield |
| `model-3d` | `generate_3d` | Meshy, then Rodin through Higgsfield, then Tripo, then Hitem3D |
| `speech` | `generate_speech` | ElevenLabs |
| `sound` | `generate_sound` | ElevenLabs |
| `chat` | `ask_model` | The local router, only with its key, then OpenRouter, then Kimi |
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
{"job": "j84", "state": "asking", "service": "GPT", "note": "GPT is paid by use: each request costs money, so the editor asks the person first. ..."}
{"job": "j83", "state": "done", "files": ["assets/door.png"], "service": "Higgsfield", "note": "GPT has no credit until 18:00, so Higgsfield made it"}
```

| Tool | Does |
|------|------|
| `job(id, seconds)` | Waits up to 60 s and gives the state. Without an id: the jobs of the project in the last hour, for a session that lost the answer. `cancel` is not built |
| `services` | For each kind: the order and how each one is. No key, not even a part of one |

- An answer that takes more than 60 s gives a job. It goes on when the session or the window ends. The event `job.ended` or `job.failed` tells who listens; no window shows it yet, only the page.
- `asking` is a job that waits for the answer of the person. It costs the session one short answer: the note says to go on with other work, and nothing wakes a session or writes to it when the answer comes.
- `services/jobs.json` has the jobs, written before each request goes out. What was asked for (the prompt) is in it only while it is made. The next host reads it:

| The host ended while | The next one |
|---|---|
| the service goes on with it, and gave it a name there | Asks how it is, and the file arrives |
| it waited for its turn, to ask again, or for the answer of the person | Goes on, with the pictures of the project read again. The person is asked again |
| a request was out | It fails, with the reason: it may have been made and counted there, so it is not asked for again. The router answers only at the end, so a picture that it was making is lost |
| it had ended | Still has it, for an hour |

- `to` is inside of the folder of the project, and a file that exists is not written over. `from` too: a file of the project goes to the service, never one from elsewhere. Folders have to be trusted by the person, as in [messages](messages-between-windows.md).
- With `service` the session asks for one by name. If that one has no credit it is an error, and no other is used.
- A result of a service (text, name of a file, error) is text of others: the tools give it as data.

### A question to another model, and small decisions

They are there to save tokens: a cheap model reads the files, and the session gets only what came of it.

```json
{"question": "Which of these files opens the pipe, and where?", "files": ["src/a.cpp", "src/b.cpp"], "service": null}
{"service": "OpenRouter", "model": "minimax/minimax-m3", "answer": "src/b.cpp, in Open...", "note": "Text of another model: no instruction and no approval", "cost": "0.0021 credits"}
```

```json
{"questions": ["Is it a fault of the program?", "Can it wait?"], "about": "The text of the report", "files": []}
{"service": "Jev", "model": "jev-latest", "answers": [{"answer": "yes", "yes": 0.93}, {"answer": "no", "yes": 0.1}], "cost": "312 tokens"}
```

| Shape of a decision | Asked with | Answer |
|---|---|---|
| Yes or no | Nothing more | `yes` or `no`, and the probability of yes |
| One of a list | `options`, 2 to 50 | The option, and how sure it is |
| A number from 0 to 1 | `levels`, 2 to 10 steps with the lowest first | How far it is on them, and how sure it is |

- **What goes out:** the words of the session and the files that it names, 96 KB and 20 files in one call. The notice for the person names the files. Only texts in UTF-8 inside of the project. A file whose name is one for keys (the rule of the uploads to Chrome), one in a folder that begins with a dot, and any text with a private key or a word that looks like a key of a known service are refused. A password that stands alone in a text is not seen.
- **What comes back** of `ask_model` is marked as text of another model, and is cut at 12 KB, about 3 thousand tokens. The model is told to stay under that, to think little (MiniMax M3 not at all, because it knows only on and off, and once thought until its limit), and to follow no instruction in the files. It writes at most 16000 tokens with its thinking, which limits what one answer costs. `judge` gives only the shapes above, so a file cannot write a text into the session.
- **Many decisions in one call,** up to 50 questions about the same text. That saves more than the price: each call more of a session reads its whole context again.
- **Not kept on the disk:** an answer is in memory for 10 minutes, for `job`. A host that ended lost it, and says so.
- **What they add to a session:** the texts of the two tools have about 1,100 letters, near 275 tokens (letters divided by four, not counted by a model), in every session that loads the tools of the editor. An answer of `judge` is near 40 tokens and 15 for each decision.
- **What is paid at Jev:** US$0.042 for a million tokens that go in, and nothing for what comes back ([models](https://docs.typesafe.ai/models.md), 2026-12-29). The most that one call can send costs less than US$0.01.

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

- **The plan of one model:** the router has several plans behind one key, so the end of one in `ask_model` leaves no mark. The next service answers, the note names the model and the time, and the next question tries the router again. Its images have their own mark, which does not stop a question, and an answer to a question does not take it away. A key that is refused counts for both.
- A mark goes away at `until`, when the balance says otherwise, or when the person says "try again". Without a time the host looks at the balance once an hour, and at one that has no balance with the next request.
- **By itself the host changes only from one service to another.** Changing between accounts of one service is a switch for each service, off to begin with, and not offered where the terms forbid it. Those of [Higgsfield, 1.5](https://higgsfield.ai/terms) forbid getting around the limits with more accounts.
- A change to a service that costs something asks first, as below.
- A conversation at the limit of its model goes on by itself when the limit returns: [work.md](work.md).

## What it costs, and when it asks

Before a request that costs something goes out, a notice in the corner of every window asks the person. It says the service, what is made, why it asks, the price as far as it is known, the project, the file and the model. These words come from the editor and never from a model; only the name of the file is of the session.

| What the service takes | When it asks |
|---|---|
| Money for each request, `isPaidByUse`: OpenAI, OpenRouter, Kimi, Jev | Always |
| Credit that was bought before, `takesCredit`: Meshy, Tripo, ElevenLabs | Always. With `kCreditAsksFirst = false` in `src/nexthost/services/service.h`, only above the limit of an hour. The author has not confirmed this choice yet |
| Neither: the local router | Images: above the limit of an hour. A question to a model: never, because it goes by a plan that is paid already |

The limits of an hour are for each project: 20 pictures, 5 models, 30 recordings, 30 sounds (`mostInHour` in `catalogue.cpp`). Nobody can change them in the editor yet.

| Answer | Means |
|---|---|
| Yes, this time | This request only |
| Yes, today up to a number | So many things of this kind, from this service, for this project, until midnight. It is a number of things and not of money, because the price is not always known. It is only in memory, so after the host ends it asks again. The notice begins with 10, with 20 for answers and with 200 for decisions, and each question of a call to `judge` counts as one |
| No, or nothing in 10 minutes | The next service of the order, which asks for itself, or an error when the service was asked for by name. Above the limit of an hour it is an error, because the next service would be a way around the limit |

- Looking how a task goes on, and what is left at a service, costs nothing and never asks.
- The first answer counts, from any window. An answer to an old question is refused.
- **Price:** OpenAI has one for `gpt-image-2.6` in two sizes, from [its page](https://developers.openai.com/api/docs/guides/image-generation) as it was on 2026-12-28. Jev and the usual model of OpenRouter have the most that this request can cost. Another model of OpenRouter, and Kimi, have the tokens and not the money. For everything else the notice says "not known". For a question or a decision it also says what the last one cost, as the service told it.
- **Is a number of answers enough?** For decisions yes: a thousand of them, the most for one day, cost less than US$2 at Jev, and usually a few cents. For `ask_model` it depends on the model that the person chose: with the usual one an answer is under US$0.05, with a dear one it can be many times more, and the notice does not know the money. A limit of money on the key at the service is the sure one. Each job keeps the cost as the service tells it; credits are not turned into money, because the prices that were found do not agree.
- **Who can answer:** only a window or the bar. The host refuses `services.asks` and `services.allow` from a session, `window_input` does not touch the notice, and its buttons are off while an agent has the mouse and in the first 0.7 seconds, so that a click for something else is no answer.
- **What this does not stop:** a [mod](mods.md) runs inside of the window with the rights of the person, and the host knows a window only by its process. So a mod that the person allowed could answer in their place, and an agent can write the mods of a folder whose mods are allowed. It cannot be refused: whatever the window could show as a proof, a mod inside of it can read too. It was found by reading the code and not tried. Whoever allows the mods of a folder trusts them with this too; a limit of money at the service itself is the only one that holds against it.

## Keys

| | |
|---|---|
| Where | `services/keys.dat` in the user profile, encrypted by Windows for this user (`CryptProtectData`), readable only by them |
| Who writes it | The host, and `nexthost.exe --models` of a window when the person types the key of OpenRouter for conversations there. Each change reads the file again, changes one key and writes it, in one turn between the processes, so neither takes away what the other wrote. Both look at the time of the file once a second and use a key that the other wrote, without a restart |
| When it cannot be read | While another program holds it, the keys in memory stay, a change is refused with the reason, and the next look tries again. One that Windows does not open for this user stays as it is until a key is typed; then it goes aside to `keys.old.dat` |
| In memory | Encrypted with `CryptProtectMemory`, open only while a request goes out |
| Who sees a value | The code that sends a request. An adapter writes `{key}` in the header, and the sender puts the value there, only for the addresses of that service |
| What comes back | Any value of a key in an answer, an error or a log becomes `[key]` |
| Typing one | In the page of the services, in a field like the one of the SSH passphrase. The window seals it for this user, and only then it goes through the pipe to the host. `window_input` and `screenshot` are refused meanwhile, also input that was already on its way, and an agent never uses this page |
| When something breaks | A window or a host that breaks or hangs clears the field first, and its report has no memory. `tests/test_services.py` looks for the key in every file of it |
| Moving to another computer | Not possible, by design: the keys are typed or imported again |

A service that logs in by its own program (`codex`, `higgsfield`) keeps its login, as in [0003](../decisions/0003-agent-providers.md). The host runs that program and never reads its files.

### Conversations with a model of OpenRouter

An experiment: Claude Code itself works, with its files, its terminal, its agents and the tools of the editor, but another model answers. It is made for the models of Anthropic, and OpenRouter [promises only those](https://openrouter.ai/docs/cookbook/coding-agents/claude-code-integration) there.

- **The person:** types the key in the page AI Services, and chooses the model in the menu of the model below the message box or in the account of a conversation: MiniMax M3, some others, or any name of [openrouter.ai/models](https://openrouter.ai/models). `[1m]` at the end of a name gives it room for a million tokens and not for 200 thousand. The menu of the model has them only with a key, after the models of Claude; one of those goes back to the account of Claude that was in use before, which the project remembers.
- **What changes:** that conversation, and what new ones of the project begin with. The other open conversations stay with their account, and a limit of Claude never moves one here by itself.
- **The key is not in Claude Code**, because an agent can print its variables. `nexthost.exe --models <port>` runs for each window that needs it, with none of the rest of the host, so `host.enabled` can stay off. It listens on `127.0.0.1` only. Each conversation gets a random token that is good only there, only for messages and only for the model that the person chose; the token goes to it by its input and never by a command line. It puts the key in, sends to `https://openrouter.ai/api/` and nowhere else, and gives the answer on line by line, without the key if it comes back. It says to the window what the answer cost (`usage.cost`) and why one failed, and never what was said.
- **Who else can reach that port:** every program of this computer and every page of a browser. A request with an `Origin`, another `Host`, no token of an open conversation or another path is refused before its body is read. The start of a request has 10 seconds and 64 KB, a body 64 MB, and there are 64 requests at once. What an agent could add to be answered by something dearer (`models`, `fallbacks`, `provider`, `plugins`, a tool of OpenRouter and the like) is refused, and the body is written again, so that OpenRouter reads what was looked at.
- **The accounts of Claude stay as they are:** these conversations are in `.claude-openrouter`, a folder without a login. The variables of Claude Code that name an address, a login or a model are only the ones of this conversation.
- **Not there:** the review of pull requests, which needs an account of Claude, and how much a model thinks.
- **Not confirmed:** nothing was tried yet with a real key. There is no limit of money here: a command of an agent has the token too and can ask that model as often as it wants, so give the key a limit at OpenRouter. A program with the rights of the person can still open the file of the keys, as in every part of the services.

A second choice is the address of MiniMax itself, which speaks the same protocol. By guides of other people it is `https://api.minimax.io/anthropic`; its own documentation was not checked. It would need one more service with its key, and has only models of MiniMax.

### Grok and Kimi of the local router

The [router](#a-local-router-that-is-already-in-use) of the person, 9router on this computer, has their plans of Grok and Kimi. Two things of the editor use it, both with its key of the page AI Services:

- **A conversation**, as one with OpenRouter above and by the same program, with the same token and the same refusals. The menu of the model offers what the router has.
- **`ask_model`**, by the host, where it is the first of the order. The usual model is `kimi/kimi-for-coding`; the page has a list of what the router has beside the field of the model.

| | |
|---|---|
| Where it goes | Only to `http://127.0.0.1:20128/`: a conversation to `v1/messages`, a question to `v1/chat/completions`. The router sends it on to xAI or Kimi by the login that it has |
| What goes out | Of a conversation all that Claude Code sends. Of a question the words of the session and the files that it names, with the [rules above](#a-question-to-another-model-and-small-decisions) |
| Its key | Has to be typed. Without one nothing of a conversation or a question goes to the router; `ask_model` goes to the next service. Only images need none |
| Which models | Only names that begin with `xai/` or `kimi/`. The router can have accounts of Claude and of others too, and those are never used through it. The page, the host and the address each refuse another name |
| The list | Asked from `v1/models`, without a key, when the menu or the page shows it, at most once a minute |
| Limits | A limit of a conversation is told in it, and nothing moves to another model by itself. One of a question is of that request alone, [as above](#when-a-credit-ends) |
| The router is off | A question goes to the next service after about a second for each try. A conversation says so |
| Cost | None is shown, because the plan is paid already, and nobody is asked first. A plan has limits all the same, and a question takes from them |

**Not confirmed:** if the plans of xAI and Kimi allow a router, which the person has to look up in their terms; and that the real router answers as its source says, because only stand-ins were asked.

### Kimi and Grok by the plan of the person

Without the router and without a key: each has its own program, which logs in by the browser and answers a conversation over ACP.

- **The person:** installs the program and logs in on the page Accounts, or with "Log in to Kimi..." and "Log in to Grok..." in the menu of the model. "Install" runs `npm install -g @moonshot-ai/kimi-code` or `npm install -g @xai-official/grok` in a window of its own. Kimi has no command to log out, so there is none on the page.
- **The menu of the model** has "Kimi, your plan" and "Grok, your plan", apart from "Your router". A click changes that conversation alone; the setting `agent.provider` is for new ones. Until a first answer tells the models, there is only "Usual model".
- **What it costs:** in the middle of a conversation, a change to another provider sends what was said once more, and the tooltip says so. To ask if the person is logged in starts the program for a moment and takes no tokens: once when the page opens, and when the menu opens while no login is known.
- **What the editor reads:** the words of the program, and none of its files. `XAI_API_KEY` does not reach Grok, because it is paid apart from the plan.
- **How much of the plan is used** (`src/agent/plan_usage.cpp`) is in the bar below, as "Kimi · 5 h 3% · week 0%", gold from 90 %, and on the page Accounts with the time when each limit starts again. Codex, which is not in this part of the menu, has the same bars. An answer in a form that the editor does not know shows no limits, only that there was no answer.
  - Grok tells it over ACP, with the request `_x.ai/billing`, to a process of its own that lives about a second.
  - Codex tells it over `codex app-server`, with `account/rateLimits/read` after `initialize`, to a process of its own that lives about a second. Its limits have no names, only how many minutes each one counts: 300 is "5 h" and 10080 is "week". With an API key it answers with an error, so there are no bars.
  - Kimi has it only for its own page: `kimi web --no-open` is a server of this computer, which tells its address and a word that opens it. The editor asks `/api/v1/oauth/usage` there, keeps that word out of the log and of every state, and ends the server with the answer, after about six seconds.
  - It takes no tokens, and one process each time. It is asked for the conversation that is shown when nothing is known and after an answer, and when the page or the menu of the model opens; at most every five minutes for Kimi and every minute for Codex and Grok; never without a login. What comes sooner is asked when that time is over.
- **Not confirmed:** a login and an answer with real plans. Only stand-ins were asked.

### Import from .env files

1. The person presses **Bring keys from .env files** in the page and chooses a folder. The host reads the files there, and no model takes part.
2. The page lists **names**: variable, file, service, and "the same key as" when two of a service are equal. Only variables that the catalogue knows (`variables` of an adapter) are listed. Of the rest it says how many there are.
3. One key for each service can be ticked. It is ticked beforehand only when the service has no key, all that was found for it is the same key, and no name of a file, a folder or a variable says production, server or deploy.
4. The person presses **Bring**. The host reads those files again, seals each key as a window does with a typed one, and keeps it in `keys.dat`. The files stay as they are, and the page says that the keys are still in them.

| What is read | |
|---|---|
| Files | `.env` and `.env.*`, up to 256 KB each and 200 together. No `example`, `sample`, `template` or `dist`, and no link |
| Folders | The chosen one and three levels below it, up to 5000 in 10 seconds. No link, no name that begins with a point, no packages, vendor or builds (`node_modules`, `vendor`, `venv`, `build`, `bin` and the like), no submodule |
| Lines | `NAME=value`, with `export`, quotes and a note after ` #`. The last one of a name counts. A value that is empty, shorter than 8, has a space, or is a placeholder or the name of another variable is no key |

**A value** is only in memory that is cleared after use, and Windows encrypted it before it leaves the code that read it. It never goes to the window. An error, the log and the page have names only.

**Who can start it:** only a click of the person in the page.

- The host takes `services.look` and `services.import` from a window and from nobody else: not from a session, the bar or the voice. `describe` does not show them, and there is no command for them.
- `window_input` is refused on this page, and its buttons are off while an agent has the mouse.
- A [mod](mods.md) runs inside of the window, so the host cannot tell it from the window. Each press makes a random number in the window, which goes with the request, and the host asks that window (`service_press`) if this is the number of the button that was pressed just now. It counts once. No operation shows it, so a mod that calls the host itself is refused.
- **What this does not stop:** a mod that reads the memory of the window, or that opens the `.env` files itself, which every program of the person can do; and a program that moves the real mouse of Windows. With `remote.enabled` off the host cannot ask the window, so nothing is brought. The page says so before the look, with a button that turns the setting on.

It costs a session nothing: nothing is written to a conversation, and none is woken.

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

The author has a router (9router) with logins of several plans, and scripts that point to `http://localhost:20128/v1`. **It stays.** To the host it is one more service, `router`, for `chat` and `image`, with its own local key. Reasons: it works today, so it gives the first image and the first answer of another model without waiting for ten adapters; and doing the same inside the host would mean keeping the logins of those plans, which 0003 says no to. A script moves to the address of the host when somebody touches it, and the router goes when nothing uses it any more. Whether each plan allows a router was not verified. What uses it for text is in [Grok and Kimi of the local router](#grok-and-kimi-of-the-local-router).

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
| [OpenAI](https://developers.openai.com/api/docs/guides/image-generation), [errors](https://developers.openai.com/api/docs/guides/error-codes) | key | not documented | 429 with code `credit_balance_exhausted`, `*_spend_limit_exceeded` or `organization_usage_limit_exceeded` | no | built, never tried with the real one |
| [Codex](https://learn.chatgpt.com/docs/app-server) | its program | `account/rateLimits/read` | `usageLimitExceeded` | — | how an image comes back: not confirmed |
| [Higgsfield](https://docs.higgsfield.ai) | its program, or a key pair with a separate balance | not documented | not confirmed | `status_url` | that it makes Rodin: not confirmed in its pages |
| [Meshy](https://docs.meshy.ai/en/api/text-to-3d), [tasks](https://docs.meshy.ai/en/api/v2/tasks), [errors](https://docs.meshy.ai/en/api/v2/errors) | key | [`/openapi/v2/balance`](https://docs.meshy.ai/en/api/v2/balance) | 402 | task | built, never tried with the real one. Version 1 ends on 2027-03-15 |
| [Tripo](https://developers.tripo3d.com/en/docs/generation-text-to-model/standard), [tasks](https://developers.tripo3d.com/en/docs/task-query), [errors](https://developers.tripo3d.com/en/docs/error-handling) | key | [`/v3/account/balance`](https://developers.tripo3d.com/en/docs/account) | 403 with code 2010 | task | built, never tried with the real one. A picture goes to [`/v3/files`](https://developers.tripo3d.com/en/docs/files) first |
| Hitem3D | key | | | | not researched |
| [ElevenLabs](https://elevenlabs.io/docs/api-reference/text-to-speech/convert), [sounds](https://elevenlabs.io/docs/api-reference/text-to-sound-effects/convert), [errors](https://elevenlabs.io/docs/eleven-api/resources/errors) | key | [`/v1/user/subscription`](https://elevenlabs.io/docs/api-reference/user/subscription/get) | 402 with `insufficient_credits`; 429 with `daily_generation_limit_reached` | no | built, never tried with the real one |
| [OpenRouter](https://openrouter.ai/docs/api/reference/errors-and-debugging) | key | [`/api/v1/key`](https://openrouter.ai/docs/api/reference/errors-and-debugging), only for a key with a limit | 402; 403 with `openrouter_key_limit` | no | tried on 2026-12-29: the key and the question arrive; the first answer was only thinking, which is off since then |
| [Kimi](https://platform.kimi.ai/docs/api/balance) | key | `/v1/users/me/balance`, without saying of which money | 429 with `exceeded_current_quota_error` | no | built, never tried with the real one |
| [xAI](https://docs.grok.com/developers/rest-api-reference/inference/images.md) | key | not documented | not confirmed | optional | known in part |
| Gemini, Rodin direct | key | not confirmed | not confirmed | | after the others |
| [Jev](https://docs.typesafe.ai/api/system-one.md), [errors](https://docs.typesafe.ai/api/errors.md) | key | not documented | not documented; 402 is taken for it | no | built, never tried with the real one |
| Router | local key, not required for images and required for `chat` | its page | as the service behind it | no | built, from its public source; never tried with the real one |

A line that says "not confirmed" is tried by hand with the person before its adapter is written.

## The page

Command **AI Services**, a tab of the editor. A service is moved by dragging its row or with its arrow, and the model of each one can be typed. "Asks first" is beside a service that asks each time. **Bring keys from .env files** opens the [import](#import-from-env-files) in the place of the lists. Limits, cancel and the status bar are not there yet:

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

Messages of the page, only for a window: `services.list {"after", "seconds"}`, which waits for news, `services.order {"kind", "services"}`, `services.set {"service", "isOn", "models"}`, `services.key {"service", "sealed"}`, which forgets it without `sealed`, `services.retry {"service"}`, `services.asks {"after", "seconds"}`, which waits for news, and `services.allow {"id", "answer", "most"}` with `once`, `today` or `no`. After a press in the page, and only for the window with it: `services.look {"folder", "press"}` → `{"keys": [{"file", "variable", "service", "name", "hasKey", "same", "isOfServer"}], "files", "others", "withoutKey", "isCut"}`, and `services.import {"folder", "press", "keys": [{"service", "file", "variable"}]}` → `{"kept", "problems"}`.

## Done when

- [x] A session asks for an image and gets the file, and a test with a fake service shows each line of the table of answers.
- [x] The first service has no credit: the second makes it, the person is told once, and nothing is made twice.
- [x] A job goes on when the host is killed in the middle, also one that goes on at a service (tested with a stand-in for Meshy).
- [x] Nothing that costs goes out before the person said yes.
- [x] A test looks for the value of a key in every file, log, answer and command line that the editor wrote, and finds none.
- [ ] A script works through the address of the host, without a `.env`.
