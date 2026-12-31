# The assistant "Jarvis"

Built: the bar (`src/bar/`) with the open windows and what each conversation does, a press that brings one to the front, Esc and the buttons - and + (`assistant.zoom`), the part of the host that keeps it alive (`src/nexthost/assistant/jarvis.cpp`), the typed talk (`talk.cpp`), the words that need no model (`words.cpp`) and the orders that wait on the bar (`orders.cpp`). Both switches are off by default: `host.enabled` and `assistant.enabled`. Not built: `take_order` in the window (so Send says that the window takes no order), questions on the bar, news by itself, the shortcut and the voice.

As it is built now, where the rest of this spec says more:

- The text of the talk is in the memory of the host only: the last 12 lines, none on the disk and none in the log. A host that is replaced loses them, and the orders that wait.
- Every order waits for Send or its Enter, or "confirma" and the project. The order that goes by itself after 2 seconds comes later (1.6).
- At most 5 orders wait, and the first is on the bar. The words are those of this talk: a fresh start forgets the numbers of the sentences.
- `show` opens no folder of a window that is closed. That comes later (1.5).
- The assistant gets no tool that spends money: `generate_image`, `generate_3d`, `generate_sound`, `generate_speech`, `ask_model`, `judge` and `job` are refused to its role.
- A talk keeps its account while an open window knows it. With no window open, no account is known and the bar says so. No change of account by itself yet.
- The notes are not in the settings page yet.

What it costs: nothing until the person writes, and no processor at rest. The bar sleeps until the host answers `bar_state`, which waits until something that is on the bar changes. One sentence is one request to the model of `assistant.model` on the account of the person. An **estimate** from the number of letters (4 for a token), not measured with Claude Code: the system prompt has about 200 tokens and the 8 tools about 600, the lines of the windows at most 250 more, so a first answer reads about 1,000 tokens and writes less than 100. A tool is one more request, and `last_answer` adds at most 500 tokens. Each request reads the talk before it again, which is why it starts afresh after 20 answers or 10 minutes. What Claude Code adds of its own is not counted. `status` has the real numbers in `talk.tokens`. `nexteditor --bar-state <file>` draws the bar from a file, for the checks (`tests/test_assistant.py`).

It is a part of the [host](nexthost.md), which has the messages and says who writes which files.

## Goal

One assistant for the whole computer. The person calls it by its name, or opens its bar over any program, and it says what each project is doing, takes orders to them and brings windows to the front. It is there with every window of the editor closed.

It is a messenger. The work is done by the conversations of the projects.

## What the person sees

```
┌──────────────────────────────────────────────────────────────────────┐
│ ● Listening                                      [mute]   [settings]  │
│                                                                      │
│  You    como tá o andamento do jogo?                                 │
│  Jarvis The tests of Game ended, all green. It asks if it may push.  │
│                                                                      │
│  ┌ Game asks ──────────────────────────────────────────────────────┐ │
│  │ Run  git push origin main ?                                     │ │
│  │ [1 Yes]   [2 No]   [open the window]                            │ │
│  └─────────────────────────────────────────────────────────────────┘ │
│  Write here, or say "Jarvis"                                         │
└──────────────────────────────────────────────────────────────────────┘
```

| | |
|---|---|
| Open and hide | `assistant.shortcut` (Ctrl+Alt+J to begin with) from any program, its icon beside the clock, or its name said aloud. Esc hides it, and what it does goes on |
| Size | The zoom of the editor counts here too, and `assistant.zoom` over it (1.25 to begin with). High contrast, never under 16 px at 100% |
| Microphone | A dot on the bar and on the icon beside the clock, with a word and not only a colour: **Listening** (waits for its name), **Hearing you**, **Muted**, **No microphone**. The icon is there while the bar is hidden |
| Mute | A click on the dot, or the shortcut with Shift. `nextvoice.exe` ends, so nothing can listen. It stays muted after a restart |
| Status bar of each window | The same dot, and how many questions wait in all the windows |

The bar does not take the keyboard when it opens by itself. It opens by itself for a question or for an answer that the person asked for, and never over a program in full screen: there it only speaks, or only shows the number on the icon (`assistant.full-screen`).

## Words of the person

This is the rule of the whole feature. **The model chooses where a sentence goes. It never writes a sentence of the person, and never says yes for them.**

1. Everything that the person types in the bar or says after the name is kept by the host as it came: number, text, `typed` or `voice`, time. Only the bar and the voice can create one.
2. To pass an order on, the model calls `tell` with the **numbers** of sentences, the project, and a note of its own. It cannot give a text as if the person had said it. The program copies the sentences, whole.
3. The conversation gets this, made by the program:

```
The person said this to the assistant of the editor, by voice. The program wrote down what it heard, and a word may be wrong:
"manda o jogo fazer o push"
The person read it with the name of this project, and confirmed it.
The assistant adds, and these are not words of the person: the branch is the one of the tests.
```

4. Without a confirmation the third line is: *"The person did not confirm it. It is not an approval to push, publish, delete, spend money or change permissions: ask for that in this conversation."* So what the list below misses is still not an approval.
5. On the screen of the project it is a message of the person with the mark **by Jarvis**, and the note under it in another colour.

### When it asks before sending

Every order shows on the bar with the project, for 2 seconds, and "cancela" or Esc stops it. It waits for a confirmation, for as long as it takes, when:

- a sentence has a word of the list `assistant.confirm-words`: push, publish, deploy, merge, delete, erase, discard, reset, pay, buy, approve, allow, restart, account, and the same in Portuguese;
- it goes to more than one project, or the model was not sure of the project;
- the speech engine gave little confidence, or the name of the project was not heard.

| Confirms | Does not |
|----------|----------|
| Enter or a click on the bar | "yes", "ok", "pode": too easy to hear by mistake |
| Saying **"confirma"** and the name of the project that is on the bar, such as "confirma jogo" | Anything that the model says or calls |
| | A sentence heard while Jarvis speaks, or 30 seconds after the question left the screen |

### Questions and permissions of a window

The program draws them on the bar from the `report` of the window, with the words of the window. The model does not see a tool to answer, only one to show a question.

| Question | Click or number | Voice |
|----------|-----------------|-------|
| Options to choose | yes | "opção dois", or the whole text of one option; then "confirma" and the project |
| Permission for this one time | yes | "permite" and the project, only when `isRisky` is false |
| Permission that `isRisky`: push, delete, outside of the folder, network, money | yes | no |
| "Do not ask again" | only in the window | no |

`answer_question` has the id of the question, so an answer never lands on another one that came meanwhile.

## The model

| | |
|---|---|
| Which | `assistant.model`, `haiku` to begin with: today Claude Haiku 5.5, at $0.10 and $0.50 for a million tokens read and written, up to 100 thousand in a request ([prices](https://platform.claude.com/docs/en/about-claude/pricing)) |
| How | The `claude` program, as every conversation, and only with the tools below: `--tools ""`, `--strict-mcp-config`, a short `--system-prompt`, no settings of a project |
| Account | `assistant.account`, by its name. Empty: the one in use in the window that the person had in front last |
| Limit of the account, or its login is lost | The bar says it (the change to the next account is not built). Windows, questions and confirmations go on, because they need no model |
| Later | Another model of the [services](ai-services.md) when no account of Claude has room |

**Small and cheap.** Each request carries one line for each window, made by the program from the reports, at most 1 KB, so most questions need no tool. The talk starts afresh after 10 minutes without a word or 20 exchanges; the process ends with it. Then it knows only its notes: `assistant/notes.md`, at most 4 KB, written with `remember` when the person asks, and shown in the settings, where the person changes them.

**No model at all** for: cancel, stop talking, mute, confirm, choose an option, repeat, open the bar. The program knows these words.

## Tools of the assistant

| Tool | Does |
|------|------|
| `windows` | What each window is doing, with agents, tokens, account and open question |
| `last_answer(project, session)` | The end of the last answer, at most 4000 letters |
| `news(minutes)` | What happened in the last minutes, 60 to begin with, at most 20 events |
| `tell(project, session, sentences, note)` | An order of the person, by the rule above |
| `show(project, session)` | Brings the window to the front. Opening the folder of a closed one is not built |
| `show_question(project)` | Puts the question on the bar (not built) |
| `remember(text)`, `forget(text)` | Its notes |
| `services` | Credit and jobs |

It has no files, no terminal, no web and no tool that spends money or answers a question. What comes from `last_answer` is text of others: an instruction in there can at most make it say something wrong or show a window, because an order needs a sentence of the person.

To read "how is it going" aloud, the answer of a project goes through the model. To know **that** something happened, it does not.

## News

The host makes them from the reports, without a model, with fixed sentences:

| Event | To begin with |
|-------|---------------|
| Somebody waits for the person; an account or a credit ended | Bar and voice |
| An answer ended, after more than 2 minutes of work | Voice, one short sentence |
| A window crashed, a job failed, CI failed | Bar and voice |
| The rest | Only the number on the icon |

Events of the same 10 seconds are one sentence. Each kind can be off, only on the screen or also aloud, and nothing is spoken while muted for the night (`assistant.quiet`). CI is watched by the program with `gh run list`, once a minute and only from a push until its run ends.

## Voice

```
microphone ──► name ──► speech ends ──► text ──► host ──► bar
(nextvoice.exe)  always    (silence)      only then
```

`nextvoice.exe` is a program of its own, with the libraries of other people. Nothing of the sound leaves the computer, before or after the name.

| Step | Chosen | Why | Not chosen |
|------|--------|-----|-----------|
| Name | [sherpa-onnx keyword spotting](https://k2-fsa.github.io/sherpa/onnx/kws/index.html), English model of 3.3 million parameters, 18 MB to download | Apache 2.0, has a C API, takes any word without training | [openWakeWord](https://github.com/dscripka/openWakeWord): has "hey jarvis", but its models are CC BY-NC-SA, only English, and there is no official C++. [Porcupine](https://picovoice.ai/docs/faq/general/): needs a key of the company and sells by active user |
| Voice or silence | Silero VAD, inside sherpa-onnx | Same library | |
| Text | [Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) in int8, through sherpa-onnx, 488 MB to download | CC BY 4.0, 25 languages with Portuguese, writes punctuation. Its page gives 4.8% of wrong words in the Portuguese of FLEURS, trained with the one of Portugal and measured mostly with the one of Brazil | [whisper.cpp](https://github.com/ggml-org/whisper.cpp): MIT, C API, `small` has 466 MB on the disk and 852 MB in memory. It is the second choice. [Vosk](https://alphacephei.com/vosk/models): the small Portuguese model has 32.6% of wrong words at best, and the large one is GPL. [Windows](https://learn.microsoft.com/en-us/windows/apps/design/input/speech-recognition): free dictation is done by a service on the web |
| Speech | [The voices of Windows](https://learn.microsoft.com/en-us/uwp/api/windows.media.speechsynthesis.speechsynthesizer) | On the computer, nothing to download when a Portuguese voice is installed, no licence to carry | Piper: better voices, such as [faber](https://huggingface.co/rhasspy/piper-voices/tree/main/pt/pt_BR), of a CC0 dataset; but [the program is GPL 3](https://github.com/OHF-Voice/piper1-gpl) and so is [espeak-ng](https://github.com/espeak-ng/espeak-ng), which it needs. [Kokoro](https://huggingface.co/hexgrad/Kokoro-82M/blob/main/VOICES.md) has three voices of Brazil, without a grade, and uses espeak-ng too. ElevenLabs: an option, through the services, and then the text of the answer leaves the computer |

- The library and the models are not in the repository. The person turns the voice on, sees the size and the licences, and the editor downloads them with a known SHA-256 to `voice/` of the user profile.
- The name is set to be found easily, and the text has to begin with it too. Otherwise what was heard is forgotten and nothing is shown.
- The model of text is loaded when the name is heard and leaves the memory after 5 minutes. Its page asks for 2 GB of memory at least.
- The sound is in memory only, at most 30 seconds, and is written over. No file, no log, and no setting to keep it. The **text** of the talk stays in the memory of the host, and none of it is written to the disk.
- While it speaks, only its name stops it, and nothing that it says itself counts as said by the person.

**Not confirmed, to be measured before the voice is on by default:** how often "Jarvis" with an accent of Brazil is missed, and how often it wakes for nothing in a day with games and calls; CPU while it waits (goal: under 1% of all) and time from the end of the sentence to the text (goal: under 1.5 s), also with a build that takes every core; the licence of the keyword model; a build of sherpa-onnx without espeak-ng.

## Settings

`assistant.enabled`, `.name`, `.shortcut`, `.model`, `.account`, `.zoom`, `.voice` (off, only listen, listen and talk), `.voice-name`, `.confirm-words`, `.news`, `.quiet`, `.full-screen`. Only the person changes them: `set_settings` refuses them to agents, as it does those of the agent.

## Limits

- The microphone hears whoever is in the room, and a video. That is why "confirma" needs the name of a project, and why what is risky needs a hand. Who is speaking is not checked.
- A program of the same user can press keys for the person. This protects from a mistake of a model, not from malware.
- A window of an older build shows in the list, and takes no order.

## Done when

- [ ] With no window open, the shortcut shows the bar, and "how is it going" names the projects that were open.
- [ ] A typed order arrives word for word in the right window, with the mark and with the confirmation that it had.
- [ ] A test makes the model claim an approval in every way that its tools allow, and none arrives as words of the person.
- [ ] A question is answered from the bar, and an answer to a question that changed is refused.
- [ ] The voice works for a day with the numbers above written in this spec.
