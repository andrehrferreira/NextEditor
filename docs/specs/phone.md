# The phone: each editor and its agents on a page

Built: the page, the code and the yes that connect a phone, the way through Tailscale, answers and messages. Not built: a notice on the phone while the page is closed (see [Still open](#still-open)). Off by default: `phone.enabled`, which needs `host.enabled`.

It is a part of the [host](nexthost.md).

## Goal

The person leaves the desk and still sees what each open editor does, step by step and agent by agent, answers a question that would hold the work for an hour, and writes to a conversation.

## What the person sees

| Where | What |
|-------|------|
| **Phone: Connect** in the palette, and its icon at the bottom of the activity bar with a green dot while the page is on | Turns the page on, gives it to the devices in Tailscale, makes a code, and lists the phones that are connected |
| The list on the phone | Each window with its project and folder, and in it each conversation: state, model, account, agents at work, the start of the last answer, and the question that waits. What waits is counted at the top and in the title |
| A conversation | The last 80 entries as a talk: the person on the right, the answers over the whole width with their tables, lists and code. The steps between two answers stand together in one line, which says what goes on and opens to each of them: what it was asked, the lines that it changed and what it answered |
| Pictures | In the conversation: those that the person sent, those that a tool gave and those that an answer names. A press shows one large |
| The agents | How many there are, and each one under the one that began it, with what it does now, its time, its tokens, how many tools it used and the model it was asked for. A press opens its own steps |
| A question | Whole, with its choices. A yes to something risky needs a second press. A detail over 16,000 bytes is not shown whole, so its yes is only in the editor |
| The box | A message to the conversation, with up to 6 photos, which the phone makes as small as the model looks at. On the screen of the editor it has the mark **from the phone**. With nothing written, its button stops the answer |

With more than 820 pixels the list and the conversation are beside each other, so the same page works on a tablet or another computer.

## The way

```
phone ──HTTPS, in the network of Tailscale──► tailscaled of this computer ──► 127.0.0.1:47810 (nexthost.exe) ──pipe──► each window
```

The host listens on 127.0.0.1 alone. `tailscale serve --bg --https=<port> http://127.0.0.1:<port>` brings the page to the other devices of the person, with a certificate. The host runs that command after a press, and its `off` when the page is turned off. It never uses Tailscale Funnel, which would be the internet.

`phone.port` is the port of the address in the network. On this computer the host takes the same one, then the one of the last time, then any free one: another program can have it, and Windows keeps whole ranges for containers. `host/phone/share.json` has that port and that the page is shared, so the host shares it again after a start.

An agent that the person told to can begin all of this with the tool `start_phone_page`: it turns the page on, runs `tailscale up` when Tailscale is off, shares the page and opens the window. It cannot make a code or press **Allow**, so it connects nobody.

## Who gets in

All of it has to be right, and the host looks at it again for each request:

1. **The name of the address** is `127.0.0.1`, `localhost` or one that ends in `.ts.net`. So a page of the internet cannot reach this one under a name of its own.
2. **The person.** Through Tailscale, `Tailscale-User-Login` has to be the login of this computer. Tailscale writes this header and takes away one that came from outside. Another person of the same network gets nothing, and a request that came through Funnel or another program that brings requests here is refused.
3. **The phone.** A cookie with 32 random bytes that scripts cannot read and other pages cannot send. The host keeps only its SHA-256, in `host/phone/devices.json`.
4. For what changes something: the page itself asks (`Origin`, JSON).

A phone is connected with a code of 8 digits, which counts once, for 10 minutes and for 5 tries, **and** with a press on **Allow** in the editor. An agent can take a picture of the window and read the code, but it cannot press there, and the host asks the window if it was the person ([as for the keys](ai-services.md)).

Who has a connected phone can let an agent run a command on this computer. So the phone never gives more than the one yes: there is no "always", no change of the mode, of the account or of a setting, and no command of the palette. **Remove** ends a phone at once. An agent cannot change `phone.*` with `set_settings`.

The page is three files of this project, built into the host. It loads nothing from elsewhere, and its policy forbids that. Everything in it is text of others and is never read as HTML.

## What goes to the phone

Only to a phone that looks, and only what it looks at. Keys in the output of a tool are hidden ([secrets.h](../../src/platform/secrets.h)). A picture goes only when its place comes on the screen, and only one that the conversation has or names: the phone asks for it by its entry and never by a path. The log has that a phone answered or wrote, and never what.

## Requests

| | |
|---|---|
| `GET /api/state?after=` | The windows, as their last `report`. Waits up to 25 s until it is another version |
| `GET /api/conversation?process=&session=&agent=&after=` | What a conversation or one of its agents says and does. The host asks the window once a second while the page looks, and answers when it is another version |
| `GET /api/step?process=&session=&tool=` | One use of a tool |
| `POST /api/pair`, `/api/leave` | Connects this phone, or takes it away |
| `POST /api/answer` | `{"process", "session", "id", "choice", "isSure"}`. The window looks at the question again before it takes the answer |
| `GET /api/picture?process=&session=&tool=&agent=&number=&index=` | A picture of a tool, or of an entry |
| `POST /api/say` | `{"process", "session", "text", "pictures"}`: at most 16,000 bytes of text and 6 pictures in base64, 12 MB in all. The host takes one large message at a time |
| `POST /api/stop` | `{"process", "session"}`. Stops the answer, as the button of the editor does |

The host asks the window with the internal operations `conversation`, `step`, `picture`, `answer_question`, `take_order` and `stop_turn` ([nexthost](nexthost.md#the-host-asks-a-window)), and the window asks the host with `phone.state`, `phone.code`, `phone.allow`, `phone.share` and `phone.forget`.

## Cost

No tokens until the person writes: a message is one turn of that conversation, as from its own box, and a photo costs what it costs there. Nothing is asked of a window while no page looks, and a page in the background asks nothing.

## Files

| | |
|---|---|
| `src/nexthost/phone/` | `door` listens and gives the page, `phone` is the part, `devices` the phones and the code, `tailscale` the program |
| `src/nexthost/phone/page.*` | The page |
| `src/remote/phone_operations.cpp` | What a window tells of a conversation |
| `src/phone_page/` | The window of the command, and its QR code |
| `tests/test_phone.py`, `tests/fake_tailscale.py` | The checks. They never meet the Tailscale of the person |

## Still open

- A notice on the phone while the page is closed (Web Push). On an iPhone it needs the page on the Home Screen. Then the host has to stay without a window, as with the assistant.
- To open a conversation from the phone.
