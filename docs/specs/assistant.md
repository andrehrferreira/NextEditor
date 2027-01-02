# The assistant "Jarvis"

Built: the bar (`src/bar/`) with the open windows and what each conversation does, a press that brings one to the front, Esc and the buttons - and + (`assistant.zoom`), the part of the host that keeps it alive (`src/nexthost/assistant/jarvis.cpp`), the typed talk (`talk.cpp`), the words that need no model (`words.cpp`) and the orders that wait on the bar (`orders.cpp`). Both switches are off by default: `host.enabled` and `assistant.enabled`. Send gives the order to the conversation, with the mark "by Jarvis" (`take_order` in `src/remote/host_operations.cpp`). An order without a risky word goes by itself 2 seconds after it is on the screen, and says that nobody confirmed it. A question or a permission of a window stands on the bar with its choices (`open_questions.cpp`). `assistant.shortcut` and an icon beside the clock call the bar (`src/bar/bar_call.cpp`), and news are fixed sentences (`news.cpp`), also of the runs of CI after a push (`ci_watch.cpp`). What the voice heard comes in by `jarvis_voice.cpp` only, and `voice.cpp` starts its program and says things aloud. The voice is off by default (`assistant.voice`), and was never tried with a microphone or a loudspeaker.

As it is built now, where the rest of this spec says more:

- The text of the talk is in the memory of the host only: the last 12 lines, none on the disk and none in the log. A host that is replaced loses them, and the orders that wait.
- An order that goes by itself costs no more than one that is sent: one request in its conversation. The two seconds and the look at the words cost none.
- At most 5 orders wait, and the first is on the bar. The words are those of this talk: a fresh start forgets the numbers of the sentences.
- `show` opens no folder of a window that is closed.
- "How is it going", "como tá o andamento" and a few sentences like them (`words.cpp`) are answered from the reports, without a model, so they cost no tokens and need no account. The answer has what each conversation does and the start of its last answer, and the last 6 windows that closed in the last 3 days, which the host keeps in `assistant/bar.json` with these lines. The assistant gets the closed ones only while no window is open.
- The keys show the bar with the keyboard, and hide it when it has the keyboard already. Keys that another program has, or that are none, are refused: those of before go on, and the bar and a notice of Windows say it.
- The number on the icon is the questions that wait and the news since the bar was hidden. Windows 11 can keep a new icon under the arrow beside the clock, until the person drags it out.
- The assistant gets no tool that spends money: `generate_image`, `generate_3d`, `generate_sound`, `generate_speech`, `ask_model`, `judge` and `job` are refused to its role.
- A talk keeps its account while an open window knows it. With no window open, no account is known and the bar says so. No change of account by itself yet.
- The notes are not in the settings page yet.
- A question on the bar and its answer cost no tokens of the assistant: the program draws it and passes the answer on. The conversation goes on after it, as after an answer in its window.
- A sentence that was heard costs what a typed one costs. What is said aloud costs nothing more: it is a fixed sentence, or the answer that is on the bar already.
- An order costs the conversation that gets it one request, as if the person typed there, and about 100 tokens for its frame. A conversation with an open question, without its login or at its limit takes none, and the bar says why.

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
| Open and hide | `assistant.shortcut` (Ctrl+Alt+J to begin with) from any program, its icon beside the clock, or, with the voice, its name said aloud. Esc hides it, and what it does goes on |
| Size | The zoom of the editor counts here too, and `assistant.zoom` over it (1.25 to begin with). High contrast, never under 16 px at 100% |
| Microphone | A dot on the bar and on the icon beside the clock, with a word and not only a colour: **Listening** (waits for its name), **Hearing you**, **Muted**, **No microphone**. The icon is there while the bar is hidden |
| Mute | A click on the dot, or the shortcut with Shift. `nextvoice.exe` ends, so nothing can listen. It stays muted after a restart |
| Status bar of each window | The same dot, and how many questions wait in all the windows |

The bar does not take the keyboard when it opens by itself. It opens by itself for a question or for an answer that the person asked for, and never over a program in full screen: there only the icon has the number, and the bar comes when that program is gone. `assistant.full-screen` lets the voice speak there.

## Words of the person

This is the rule of the whole feature. **The model chooses where a sentence goes. It never writes a sentence of the person, and never says yes for them.**

1. Everything that the person types in the bar or says after the name is kept by the host as it came: number, text, `typed` or `voice`, time. Only the bar and the voice can create one.
2. To pass an order on, the model calls `tell` with the **numbers** of sentences, the project, and a note of its own. It cannot give a text as if the person had said it. The program copies the sentences, whole.
3. The conversation gets this, made by the program:

```
The person typed this to the assistant of the editor, which passes it on. The editor writes this line and copied the words. Each line of its text has "> " in front, and a \ in the tags of such a frame.
<words-of-person>
> manda o jogo fazer o push
</words-of-person>
The person read it with the name of this project, and confirmed it.
The assistant adds, and these are not words of the person and approve nothing:
<note-of-assistant>
> the branch is the one of the tests
</note-of-assistant>
```

For a heard sentence the first line says that the person said it aloud, that a program wrote down what it heard, and that a word may be wrong. It has no more right than a typed one. When "confirma" was said and not pressed, the line after the words says that the person confirmed it by voice.

4. Without a confirmation the line after the words is: *"The person did not confirm it. It is not an approval to push, publish, delete, spend money or change permissions: ask for that in this conversation."* So what the list below misses is still not an approval.
5. On the screen of the project it is a message of the person with the mark **by Jarvis**, and the note under it in another colour.

### When it asks before sending

Every order shows on the bar with the project, for 2 seconds, and "cancela", "Do not send" or Esc stops it. It waits for a confirmation, for as long as it takes, when:

- a sentence, or the note of the assistant, speaks of push, publish, delete, money or permissions, in English or Portuguese (`kAlwaysAsks` in `words.cpp`). No setting takes these away;
- it has a word of `assistant.confirm-words`: merge, restart, account and the same in Portuguese to begin with. Both lists have beginnings of words, so "delet" is also "deletar" and "deleted", and a harmless word that begins alike costs one press;
- more than one window is open and no sentence of it has the name of the project;
- a sentence of it was in an order before: it goes to two places, or the person stopped it and the model tries again. An order for another place that still stands on the bar then waits too;
- it has more than 400 letters, which nobody reads in 2 seconds;
- a sentence of it was heard, and one of these is so:
  - the confidence of the speech engine is under 0.6. The number is a guess: the real model was not measured for it;
  - no sentence has the name of the project, also with one window open, because a video can be on;
  - it has the name of another open project too, or one that sounds the same.
- the project was found only by how its name sounds ("Set 3D" for Assets3D), typed or heard. The bar shows the name that was taken.

The 2 seconds:

- They begin when the bar has drawn the order on the screen (`order_shown`, which only the bar may call), with all of it in sight, and only for the first order. The host looks once a second, so it can be 3.
- They do not run while the assistant answers, because the same answer can still give the sentence to another project. Something that the person types meanwhile starts them again after its answer.
- They do not run while a part of the order is out of sight, such as under a long question, nor on a bar that is hidden, fell, or waits behind a program in full screen, and begin again when it is back.
- When the window took it, the bar says "Sent to Site." The assistant hears that it went without a confirmation.

In the first 0.7 seconds of an order, and after a question, an order or a problem above it came or went, Send, "Do not send", Enter, Esc and "confirma" with its project do not count for it: they were meant for what was there before. Esc hides the bar then, and also while an order waits for the person.

| Confirms | Does not |
|----------|----------|
| Enter in the empty field, or a click on Send | "yes", "ok", "pode": too easy to hear by mistake |
| Saying **"confirma"** and the name of the project that is on the bar, such as "confirma jogo" | Anything that the model says or calls |
| | A sentence heard while Jarvis speaks or 0.5 s after. "Cancela", "para" and "mudo" count then too, because they approve nothing |

"Confirma" by voice is stricter than the click. It counts only when:

- all of the order was on the screen for 0.7 s before the person began to speak, and no program is in full screen;
- the confidence is 0.6 or more;
- the name is the one of the project on the bar. It may be in pieces ("assets três d"). A name that is only alike ("confirma Set 3D" for Assets3D) counts when that order is the only one that waits and no other open project sounds like it. With two orders or a tie, the bar says what it heard and asks again. "Alike" is wide: up to 3 of 5 sounds may be others, so with one order on the bar a short name is easily taken;
- no answer that was chosen by voice waits for the same project. Then the person presses the one that they mean.

### Questions and permissions of a window

The program draws them on the bar from the `report` of the window, with the words of the window. The model has no tool for them.

- The one that waits longest is on the bar. "Later" puts it behind the others, and "Open the window" brings its window to the front. A question with several parts, or where more than one choice can be taken, has only that button.
- An answer is a click, or the number of the choice in the field with Enter ("2", "option 2", "opção 2"). It counts once, and not in the first 0.7 seconds.
- A question brings the bar to the screen by itself, without the keyboard, unless its window is in front.
- When the answer does not reach the window, the bar says why and the question is back.

| Question | Click or number | Voice |
|----------|-----------------|-------|
| Options to choose | yes | "opção dois", or the whole text of one option; then "confirma" and the project |
| Permission for this one time | yes | "permite" and the project, only when `isRisky` is false |
| Permission that `isRisky`: push, delete, outside of the folder, network, money | yes | no |
| A plan, or a kind that the bar does not know | yes | no |
| "Do not ask again" | only in the window | no |

By voice an option is only marked on the bar, and "confirma" with the project answers it. Another question on the bar forgets the mark. The question has to be on the screen for 0.7 s first, as an order.

`answer_question` has the id of the question and of the request, and the window compares both with what is open there, so an answer never lands on another one that came meanwhile. Only the bar may call `answer` and `later` of the host.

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
| `remember(text)`, `forget(text)` | Its notes |
| `services` | Credit and jobs |

It has no files, no terminal, no web and no tool that spends money or answers a question. What comes from `last_answer` is text of others: an instruction in there can at most make it say something wrong or show a window, because an order needs a sentence of the person.

To read "how is it going" aloud, the answer of a project goes through the model. To know **that** something happened, it does not.

## News

The host makes them from the reports, without a model, with fixed sentences:

| Event | Setting | To begin with |
|-------|---------|---------------|
| Somebody waits for the person; an account is at its limit, or a service has no credit | `assistant.news-person` | Bar |
| An answer ended, after more than 2 minutes of work and not in the window in front | `assistant.news-ended` | Number |
| A window ended without a goodbye, a job failed | `assistant.news-failed` | Bar |
| CI failed after a push. When it passed, only the number, also with Bar | `assistant.news-ci` | Bar |

**Bar** brings the bar to the screen without the keyboard. **Number** only counts on the icon, and the sentence is on the bar when the person opens it. **Off** says nothing. Any other event says nothing here: the tool `news` has it. The voice says aloud only what has **Bar**.

Events of the same 10 seconds come together, with 5 sentences at most.

### What is said aloud

Only with `assistant.voice` at "Listen and talk": the answers of the talk, the replies to what was heard, "Sent to Site.", and news and questions whose setting is **Bar**.

- It is short. An answer ends at the last whole sentence within 300 bytes. News are the project and what became of it ("Site finished."), without the title of the conversation. A question is only announced ("Site asks for a permission."): it is read on the bar, because what was not seen cannot be answered. "Como está" by voice says one sentence for each window, the ones that wait for the person first (`aloud.cpp`). The bar has the long text each time.
- Each fixed sentence exists in English and Portuguese (`Both` in `phrase.h`), by the language of the voice of Windows that speaks. Any other language gets English. The bar stays in English.
- Nothing is said while it is muted, in the hours of `assistant.quiet` (22-7 to begin with, empty for none), over a program in full screen without `assistant.full-screen`, or while the person speaks. It is not said later: the bar has it.
- It stops when somebody calls its name, and at "para".

CI after a push (`src/nexthost/assistant/ci_watch.cpp`):

- A push is seen in the log that git keeps of each branch of a server (`logs/refs/remotes`), in the repository of the folder of each open window, whoever pushed: the editor, a terminal or an agent. The program looks every 5 seconds, on this computer only. A push of a tag, of a submodule or to another server than github.com is not seen.
- `gh run list` with the login of the person is asked about that commit a minute after the push, and then once a minute until all its runs ended. It gives up when no run began in 3 minutes, after 2 hours, when `gh` is missing or when it fails 5 times in a row. A newer push of the same branch takes the place of the one before.
- No model is asked, so it costs no tokens. It is about one request to GitHub for each minute of the runs. The editor never sees the token of `gh`, and the log has only the number that `gh` ended with, never its words or the address of the repository.
- Nothing of it runs while the assistant or `assistant.news-ci` is off.

## Voice

```
microphone ──► speech ──► name in its first words ──► speech ends ──► text ──► host ──► bar
(nextvoice.exe) always        only while somebody speaks    (silence)
```

`nextvoice.exe` is a program of its own, with the libraries of other people. Nothing of the sound leaves the computer, before or after the name. Listening and writing the text cost no tokens.

| Step | Chosen | Why | Not chosen |
|------|--------|-----|-----------|
| Name | No model of the name. Silero finds speech, Parakeet writes its first 1.75 s, and the name is looked for there, compared by how it sounds (jarvis = javis = jarves = djarvis) | Any name, no model more to download, and it finds what the model of the name missed (below) | [sherpa-onnx keyword spotting](https://k2-fsa.github.io/sherpa/onnx/kws/index.html), English model of 3.3 million parameters, at the best of 15 settings for each case: found in noise 13 of 40 calls, 19 far from the microphone, 20 and 30 in other heights of the voice. [openWakeWord](https://github.com/dscripka/openWakeWord): has "hey jarvis", but its models are CC BY-NC-SA, only English, and there is no official C++. [Porcupine](https://picovoice.ai/docs/faq/general/): needs a key of the company and sells by active user |
| Voice or silence | Silero VAD, inside sherpa-onnx | Same library | |
| Text | [Parakeet TDT 0.6B v3](https://huggingface.co/nvidia/parakeet-tdt-0.6b-v3) in int8, through sherpa-onnx, 488 MB to download | CC BY 4.0, 25 languages with Portuguese, writes punctuation. Its page gives 4.8% of wrong words in the Portuguese of FLEURS, trained with the one of Portugal and measured mostly with the one of Brazil | [whisper.cpp](https://github.com/ggml-org/whisper.cpp): MIT, C API, `small` has 466 MB on the disk and 852 MB in memory. It is the second choice. [Vosk](https://alphacephei.com/vosk/models): the small Portuguese model has 32.6% of wrong words at best, and the large one is GPL. [Windows](https://learn.microsoft.com/en-us/windows/apps/design/input/speech-recognition): free dictation is done by a service on the web |
| Speech | [The voices of Windows](https://learn.microsoft.com/en-us/uwp/api/windows.media.speechsynthesis.speechsynthesizer) | On the computer, nothing to download when a Portuguese voice is installed, no licence to carry | Piper: better voices, such as [faber](https://huggingface.co/rhasspy/piper-voices/tree/main/pt/pt_BR), of a CC0 dataset; but [the program is GPL 3](https://github.com/OHF-Voice/piper1-gpl) and so is [espeak-ng](https://github.com/espeak-ng/espeak-ng), which it needs. [Kokoro](https://huggingface.co/hexgrad/Kokoro-82M/blob/main/VOICES.md) has three voices of Brazil, without a grade, and uses espeak-ng too. ElevenLabs: an option, through the services, and then the text of the answer leaves the computer |

- The library and the models are not in the repository. The person turns the voice on, sees the size and the licences, and the editor downloads them with a known SHA-256 to `voice/` of the user profile.
- Licences: sherpa-onnx 2.0.4 is Apache 2.0 (the build without speech synthesis, so without espeak-ng), ONNX Runtime MIT, Silero MIT, Parakeet CC BY 4.0.
- The name has to stand in the first words, after two short words that call at most ("Ok, Jarvis"). Otherwise what was heard is forgotten and nothing is shown.
- The model of text is loaded when somebody speaks, not when the name is heard, because it is what finds the name. It leaves the memory after 5 minutes without speech. Its page asks for 2 GB of memory at least.
- The sound is in memory only, at most 30 seconds, and is written over. No file, no log, and no setting to keep it. The **text** of the talk stays in the memory of the host, and none of it is written to the disk.
- While it speaks, it looks each second at the last 2.5 s for its name, at any place. Only its name stops it. It does not listen for the name in a sentence of its own that has it.

**Measured** (2027-01-01, 32 threads, sound from files made with the Windows voices Maria and Daniel, so no human voice):

| What | Result | How |
|------|--------|-----|
| Calls whose text was told, of 38 | clean 37, noise 37, far 38, high 38, low 37. Called 38 in all five | `--sound --fast`. Noise is 10 dB below the voice, far is 24 dB quieter with the echo of a room, high and low are another speed and height. 38 because two files are one call with the file after them |
| Woke for nothing | 0 in 8 with the name in the middle, 44 with words that sound like it, the same 44 with noise, and 660 sentences of talk (89 minutes) | Same |
| End of the sentence to the text, 97% of the computer busy | middle 1.5 s, 90% 2.6 s, worst 3.2 s; 20 of 20 calls | Real time, 20 calls. **The goal of 1.5 s is not met with a margin here** |
| The same, 71% busy | middle 0.85 s, 90% 0.88 s, worst 1.04 s; 19 of 20 calls | Same. 0.8 s of it is the silence that ends a sentence |
| Processor while nobody speaks | about 1% of one core, with or without the model in memory: under 0.1% of the computer | 40 s before the first speech, 290 s and 70 s after it |
| Processor for 20 calls in 123 s | 33 to 36 s of one core | The two runs in real time |
| Memory | 68 MB before the first speech, 830 to 863 MB while the model is loaded, 72 MB after 5 minutes of rest | Working set |
| Its own name over its own speech, of 16 calls | found 15 with the loudspeakers at 0.1 of the person, 10 at 0.3, 2 when as loud | Own speech added to the call in the file, the model alone over the same windows |

**Missed:**

- A name right after other speech, without a pause of 0.3 s. It cannot be told from talk about Jarvis, and reading all speech for the name costs several times the processor.
- Its own name while the loudspeakers are loud, as in the last row.
- The first sentence after a rest is the slowest, because the model loads: 9 s once, with 5 programs at work at the same time.

**Not proven, to be done before the voice is on by default:** a microphone, loudspeakers and a human voice, none of which was ever tried; "Jarvis" with an accent of Brazil; a day with games and calls; the time to the text on a quiet computer.

## Settings

`assistant.enabled`, `.shortcut`, `.news-person`, `.news-ended`, `.news-failed`, `.news-ci`, `.zoom`, `.model`, `.account`, `.confirm-words`. Of the voice: `.name`, `.voice` (off, only listen, listen and talk), `.voice-name`, `.quiet`, `.full-screen`. Only the person changes them: `set_settings` refuses them to agents, as it does those of the agent.

## Limits

- The microphone hears whoever is in the room, and a video. That is why "confirma" needs the name of a project, and why what is risky needs a hand. Who is speaking is not checked.
- Words out of the loudspeaker can be those of a model. So nothing that is heard while Jarvis speaks approves anything. Another program that plays a voice is not told from a person.
- A program of the same user can press keys for the person. This protects from a mistake of a model, not from malware.
- A window of an older build shows in the list, and takes no order.

## Done when

- [x] With no window open, the shortcut shows the bar, and "how is it going" names the projects that were open.
- [x] A typed order arrives word for word in the right window, with the mark and with the confirmation that it had.
- [x] A test makes the model claim an approval in every way that its tools allow, and none arrives as words of the person.
- [x] A question is answered from the bar, and an answer to a question that changed is refused.
- [ ] The voice works for a day with the microphone and the voice of a person, and the numbers of that day stand in this spec.
