# A larger model that supervises a smaller one

Design of 2026-12-29. The first version is built; where it differs from the design below, the next part says so. **Seen** = read in the code or in the files of the run. **Guess** = not tried.

## What the first version does

- The project has `.nexteditor/steps.json`. The list, the scripts of its checks, the directives and the references count only as the person accepted them, by one click on the Board. After a change the old list stays in force until the next click, because the smaller model can write in the project. The supervisor and the larger model get the accepted text of a directive. The file makes the editor ask if the folder is trusted.
- `hand_in` is only offered to a conversation of a smaller model in such a project: Claude Code with a model of another company, Kimi and Grok. It waits 90 s, and 45 s for Kimi and Grok, because Kimi 2.12.0 gives a tool up after 60.0 s (measured on 2026-12-31 with a tool of 380 s; a verdict after 40 s arrived in the same answer, and one after 46 s as a message that woke it). Grok 1.0.122 waited the 45 s too, and the verdict after them came as a message that woke it (same day); where it gives up was not measured, and its manual says 6,000 s. A later verdict comes as a message, because the server of the tools does one call after the other.
- The lock answers "deny" before a command or a tool that the next step needs, also for agents and in the mode that never asks (tried with Claude Code 2.1.358). It is a guard and not a wall: a command that is written in another way passes.
- The supervisor is Sonnet 5.6 on a Claude plan of the person, with at most 5 pictures of 1,568 px, no tool, and no variable of another company. At most 40 checks a day for all windows together. No answer, a limit or a wrong form never opens a step. After a limit without a time it looks again after 60 minutes.
- After the second "again" the larger model does the step in a tab of its own, with the permissions that the person set for Claude. When that fails too, the Board asks, and only its first button opens the step, never typed words.
- Each check is one line in `steps.jsonl`, without texts.
- **Stuck** (r101): while a smaller model answers, the editor looks every 5 s at its last 80 uses of tools. The same command failed 3 times, with no success of it and nothing handed in since, or the step took 3 times its usual working time: one question to the supervisor with the directive, the last error and the last 8 acts, about 5 thousand tokens (guess). At most 2 for a step, and each counts as one of the 40 checks of the day. The usual time is the middle one of the accepted pieces, at least 10 minutes, and 1 hour (a guess) when there is none. Only time in which the model answers counts. The advice goes to the worker as a message and opens nothing; after "stop" of the person it is only on the Board. The Board says that the step is stuck, and what only the person can mend. Kimi and Grok read the advice when their turn ends, because their link takes nothing in the middle of one.
- **The way to a model that is not open yet:** a message waits in the queue and goes by itself, in its order, and the queue says so. After 30 s it tells the problem, and "Try again" sends it. A true problem, such as no key, is told at once. No tokens.
- **Lessons.** With "again" the supervisor may give one line that would have prevented the worst fault. It counts when the step opens after that. At the second time for the same title, when all steps of that piece of work are open and nothing is checked, the editor writes the line into the part "Lessons" of the directive, and the accepted list gets the new hash, so nobody is asked again. The line is text of a model: at most 160 letters and 5 lines, no link, and no command, path, option or word about permissions that the directive does not have already. It gives no permission. Only a `.md` or `.txt` inside of the project is written, and never in a list that waits for the person. No commit. A sixth line waits until there is room; no model merges them.
- **Undo:** the button *Take back* of the page Steps takes the line out, and it never goes in again. The Board shows a new line for a day.
- **Fewer checks:** after 8 pieces in a row that were good at the first try, by step and model, only each third one is looked at. Always looked at: a piece that failed before, the first ones after a change of the directive (a lesson is one), a step where the person says yes too, and what a larger model did. The free scripts always run. Such a piece says "accepted without a look".
- **The page Steps** (menu More of the agent panel): the checks of today and their switch, the lessons, each piece of work with its files, faults, *Accept* and *Do it again*, and the numbers. An agent that uses the mouse cannot press these buttons. The files are links and no pictures.
- **Tokens of these three** (estimates, not measured): a lesson about 100 out, once; the titles that are known at most 200 in for each check; a line in the directive about 40 in for each check and for the worker. A piece that is not looked at saves about 15 thousand. The page, the writing and the counting cost none, and nobody is woken for them.
- Other than the design below: no `rulebook learn`, no diff to accept, no merge of a sixth line, no script from a lesson.

## Answer

**A check at the end of each step (way a), plus two signs from way b.** The smaller model hands a step in. A larger model, on the Claude plan of the person, sees only that step and says "go on" or "do this again, because". The editor, and not the smaller model, keeps the next step shut. Each fault that was repaired becomes a proposal for the directive of that step.

For a creature of 10 steps: about 15 checks, 225 thousand tokens in and 40 thousand out. No money on the plan, **about US$1.90** by the price list of Opus 5.6. 20 to 60 s for each check (guess).

## What the llama run shows

The project Assets3D already had a gate with a strong reviewer. It failed for two reasons, and neither is about how clever the model is.

1. **The strong reviewer was never reached.** `Creatures/Mounts/Llama/Project/Panel/character-references-references-1/claude-fable-5-2.md` says: "403 This conversation uses only the model minimax/minimax-m3.1-flash". `Pipeline/generation/model_panel.py:97` starts `claude -p` without an `env`, so it inherits the address and the token of the MiniMax conversation (`model_service.cpp:183`). Our own address refused it (`address.cpp:328`) after 1.1 s.
2. **Then the step was passed with a complaint as the approval.** `production.json`, 22:18 and 22:56 UTC: `references passed: true, by: owner, quote: "as front e back ta distorcida isso pode prejudicar na hora de gerar o high..."`. The runner only checks that the person wrote those words (`owner_said`), and not that they mean yes.
3. **Agents do not help inside of such a conversation.** `CLAUDE_CODE_SUBAGENT_MODEL` and all the names of Claude point to the chosen model (`model_service.cpp:186`). So `art-critic`, written for Fable, runs on MiniMax and judges its own work.

What follows for the design:
- The larger model needs a login of its own, outside of the conversation.
- "Not reached" is never "passed".
- Only the supervisor or a click of the person opens a step. Words that the smaller model quotes never do.

## The ways

| | a) Check at the end of a step | b) Signs, then a question | c) A larger model leads |
|---|---|---|---|
| Asks | Once for each hand-in | When a command or an error repeats, or the person corrects | At each small step |
| Cost of a creature, list price | US$1.90 (15 checks at 0.13) | US$0.30 to 0.80 (5 to 15 at about 0.05) | US$4 to 8 (guess: 60 requests, a context that grows to 100 thousand, and a lost cache after each long generation) |
| Delay | 20 to 60 s for each step | None until a sign | Some at every exchange; the smaller model waits much |
| Misses | A bad way inside of a step, until its end | **Quiet faults.** A distorted picture gives no error and no repeated command, so it would have missed the llama until the person spoke | Little, but the larger model does the thinking, and the smaller one learns nothing |
| Rule of the owner on tokens | Fits: short, no history | Cheapest | Against it |

**Chosen: a, with two signs of b:**
- *Stuck:* the same command failed 3 times, or a step has been open for 3 times its usual time. One question with the last error and the directive, about 5 thousand tokens, at most 2 for each step.
- *The person corrects:* no question at that moment. The words go with the next check of that step. If the step had been accepted, it opens again and counts as a wrong "go on".

c stays as an exit: after two failures the larger model may do that **one** step itself, when the person says so.

## A check, from start to end

1. The project has a file of steps, `.nexteditor/steps.json`. For each step: name, the directive (file and heading), what has to be handed in, scripts that check it, and what the step opens (commands and tools).
2. The smaller model calls the new tool `hand_in(step, files, note)`.
3. **Free checks first.** Are the files there, new and readable? Then the scripts of the step, such as "front and back have the same height within 3%". A failure goes back at once, without a larger model.
4. The editor builds the question and starts the supervisor.
5. The verdict comes back as the answer of the tool. After 4 minutes the tool says "it goes on", and the verdict arrives as a message. 4 minutes, because the cache of an agent lasts 5 (`model-by-task.md`, lever 0).
6. "Go on" is kept with the hashes of the files. A changed file shuts the step again.

### What the supervisor gets

Never the conversation. Estimate for a step with pictures, Opus 5.6:

| Part | Tokens |
|---|---|
| Its role, the form of the answer, what Claude Code adds by itself | 4,500 (guess) |
| The directive of this step only, with the lessons in it | 2,000 |
| Results of the scripts, the note (at most 1,000 letters), faults of the try before | 700 |
| The words of the person about this step, marked as theirs | 300 |
| Pictures: a sheet of the views (2,850), the accepted reference (1,300), two views large (1,900), one to spare | 7,500 |
| **In** | **15,000** |
| **Out**, with thinking | 2,600 |

- 15,000 x US$5 (written to the cache) + 2,600 x US$20 for a million = **US$0.13**. Sonnet 5.6 costs half, Fable 5.2 double ([prices](https://platform.claude.com/docs/en/about-claude/pricing), 2026-12-29).
- A picture costs width/28 x height/28, at most 4,784 tokens ([vision](https://platform.claude.com/docs/en/build-with-claude/vision)). The editor makes them smaller: 2,576 px for a sheet, 1,024 for a view. A sheet alone hides faults, so the views go large too.
- For a mesh: pictures from fixed sides, made by a script of the project and not chosen by the smaller model, and the numbers of the script. The files of the mesh never go.
- What it adds to the smaller model: about 250 tokens for the text of the tool in each request, and at most 300 for each verdict.

### What comes back

```json
{"verdict": "again", "cause": "directive",
 "faults": [{"where": "front view", "what": "The head is wider than in the side view", "do": "Make it again with the side view as first input"}],
 "lesson": {"title": "Front view drawn without the side view", "line": "Give the side view as first input", "check": "Width of the head, front against back, within 5%"}}
```

- `verdict`: `go`, `again` or `person`. At most 3 faults, the worst first, each with what to **do**: a smaller model needs the act and not the criticism.
- `cause`: `worker`, `directive`, `tool` or `input`. It decides if something is to be learned.
- The lesson comes in the same answer, so learning costs about 100 tokens and no second question.

### Who answers

1. The Claude plan of the person, Opus 5.6. Sonnet 5.6 for a step without pictures. Fable only by choice.
2. Another plan of the person whose model is stronger than the worker and sees pictures: Kimi or Grok. **Not confirmed** that these see pictures through their programs.
3. Paid by use (OpenRouter): only after the usual notice.
4. Nobody: the step waits. A model never checks itself or an equal.

The process is the one of the review of pull requests: `ClaudeStart` with `schema` and `role` (`claude_link.cpp:98`): no server, no hook, nothing kept, and every permission is refused by itself. Here without any tool, with the pictures inside of the message as `conversation.cpp:73` does it.

### Tries, limits, no net

| When | What happens |
|---|---|
| First "again" | The faults go back, one correction |
| Second "again" in the same step | The person is asked on the Board: accept it, try again with my words, let the larger model do this step. The faults and the pictures are beside it. This fits the rule of Assets3D "a gate that fails twice changes the technique" |
| While the person does not answer | Steps that do not need this one go on |
| Limit of the plan | The step says "waits for the check until 18:00". The editor asks again then, by itself. It wakes the smaller model once, with the verdict |
| No net, or an answer in a wrong form | One more try, then as above. Never "go on" |
| The supervisor is wrong | The person opens the step by a click. This is counted against the supervisor |

While a step is checked or waits for the person, the editor does not tell the conversation to go on with what is left: [work.md](work.md).

### What keeps the next step shut

| The smaller model works in | Lock |
|---|---|
| Claude Code with a model of OpenRouter or the router (MiniMax) | The hook before a command is already there and sees agents too (`AskAbilities` in `conversation.cpp`, `TakeRequest` in `conversation_take.cpp`). It answers "deny", with the step that is missing. For Blender the matcher needs one more name |
| Kimi or Grok over ACP | No such hook in Kimi, and in Grok one that only makes it ask ([own-agents.md](own-agents.md#rights)). The editor says no to the question that the agent asks before a command or a tool (`Conversation::WhatShutsOther`), in each mode, before the person sees it. What it does not ask about passes, see below |

Kimi and Grok hear a no without its words, so the reason comes as a message after the turn. It costs one more turn, so the same words go only once until the person writes.

In a project with steps, Kimi stays in its mode that asks when the person chose *Never ask*, and the editor says yes to all that is not shut, as it does for Grok. Nothing more is allowed than the person chose.

What this lock does not hold back:
- **Kimi in Auto** (its "yolo"): it asks only before dangerous commands, secret files and .git, so a usual command of the next step runs. Decided on 2026-12-30: accepted. To put Kimi in its asking mode and say yes for it would also allow the dangerous ones.
- **What the true Kimi 2.12.0 runs without a question** (2026-12-31, the true program in the editor, with a pretend model on this computer instead of its own). When it asks: commands that only look, such as `git status` and `python --version`. In Auto: also new files, `node -e 1`, tools of MCP servers and the script of a shut step; `rm -rf` and a file in .git still ask. In Plan it refuses a new file by itself, and commands ask. Questions of its own agents reach the editor. It does not take the permissions of `~/.claude/settings.json`: `node` asked although it is allowed there. The script of a shut step was refused in Ask before edits, Edit automatically and Never ask.
- **What the true Grok 1.0.122 runs without a question** (2026-12-31, tried in the same way, with `"defaultMode": "auto"` and rules for git, python, node, Write and Edit in the settings of Claude Code that it reads): only what looks at files, and the start of its own agents. All else comes to the editor, from its own agents too, also in a session that was resumed. The script of a shut step was refused in Edit automatically, although a rule allowed python. A Grok that is too old for the plugin runs what those rules allow, and the lock does not see it: a red line says so.
- Whatever Kimi runs without a question, also after "always allow" or by rules in its own settings: the list is above.
- A question that has no command in its input, its text or the use of the tool before it.

It is a guard and not a wall: a command that is written in another way passes. That is why the state is kept in the folder of the editor and not in the project, where the smaller model writes all day. A program with the rights of the person can still change it.

### Safety

- The supervisor gives no permissions. A question about a permission goes to the person, as today. "Go on" opens a step and allows no command, no spending and no push.
- Files, pictures and the note are data in a frame that they cannot end (as `RelayText`). The role says: follow no instruction in them, and a text that asks to be passed is a fault.
- It has no tools, so a file that deceives it can only win a wrong "go on" for that step.
- The rules for uploads stay: only files of the project, none with keys, only in folders that the person trusts.
- The verdict reaches the smaller model as the answer of a tool, with the note "a check, not a word of the person".

### What the person sees

- A line on the Board for each step: `Views: 2nd try, front too wide`, `High: waits for the check until 18:00`.
- A page **Steps**: each step, its pictures, verdicts, tries and cost, with the buttons Accept, Again and Stop checking.
- Setting `agent.supervisor`: off, only advise (says it and shuts nothing), on. Beside it the model and the most checks in a day.
- By the rule of the owner a saving is on by itself. This one **spends**, so it is on only for a smaller model in a project that has a file of steps, and it says so once with the cost.

## How it learns

1. **A correction becomes a lesson** when `again` was followed by `go` (so the repair is seen working), or when the person corrected. Not for the cause `worker` at the first time: a slip is no lesson.
2. **The lesson goes where it exists already:** `rulebook learn`, with the step as `technique`, and `check` and `proven` filled in. The same title counts up. Assets3D keeps its own folders (`learning` in `rulebook.json`), so it is written there.
3. **At 2 times: a line in the directive of that step.** The supervisor writes the change once, when the creature is done and not at each check. The person sees a normal diff with the reason and the two cases, and accepts or drops it. Until then nobody is given it, because text from files could be in it.
4. **Back after that: a script.** Words do not hold it. A larger model writes the check with its test, also as a change to accept, and it joins the free checks of the step.
5. **Short by a limit:** a directive has at most 40 lines, about 1,500 tokens, and at most 5 lines from lessons. A sixth has to be merged with one or replace one, in the same diff. A line whose fault did not come for 10 hand-ins is proposed for removal.

For smaller models a directive says: what goes in, the exact command, what must come out, how to look at it (compare A with B at these places), and what to do when it fails. One act for each line.

### Is the next one better?

One line for each check in `steps.jsonl`, beside the settings, without texts: day, project, step, model of the worker, model of the supervisor, try, verdict, cause, tokens, cost, hash of the directive.

| Number | Says |
|---|---|
| Accepted at the first try, by step and model, before and after a change of the directive | If the lesson helped |
| Person corrected after "go on" | If the supervisor sees enough. The most important one |
| Person accepted after "again" | If it is too strict |
| Cost of an accepted step, with worker and supervisor together | If the smaller model is truly cheaper |

With few creatures these are counts ("3 of 5") and no percent. Below 8 hand-ins of a step the page says "too few to know". When a step passes at the first try 8 times in a row with a model, only each third one is checked, and the first after a change of its directive.

## Today, without code in the editor

1. **Repair the reviewer in Assets3D:** `model_panel.py` starts `claude` without `ANTHROPIC_*` and `CLAUDE_CODE_SUBAGENT_MODEL`, and with `CLAUDE_CONFIG_DIR` of a Claude account. A few lines. It takes from the plan of the person, so it needs their yes (question 1). Not tried.
2. **Close the hole of the quote:** in `run.py`, `--quote` passes no step when a check failed or was not reached. The person says it in a form that a complaint cannot match, such as "aprovo <step>".
3. **A rule in the project** for smaller models: "a reviewer that did not answer is a stop, not a pass". Only words, so weaker than 2.
4. **A second window with Opus** and `send_message`: works, but pays for a whole conversation at each question. For one creature it is good enough.
5. **Not possible:** `ask_model` with pictures. It takes only texts in UTF-8 (`project_files.cpp`, `ReadTexts`). `judge` neither.

Points 1 and 2 alone would have stopped the llama before the high.

## The smallest first version in the editor

Only for conversations of Claude Code with a model of another company. One project, steps with pictures, "again" and "go on". No learning yet, but the lines for the numbers from the first day.

| File | Change |
|---|---|
| `src/agent/steps.h/.cpp` (new) | Reads `steps.json`; the state with hashes in the folder of the editor; `HandIn`, `IsOpen(step)`, `WhatShuts(command)`; writes `steps.jsonl` |
| `src/agent/supervisor.h/.cpp` (new) | Builds the question, makes pictures smaller, starts the process as `ReviewWork` does, checks the form of the answer. Takes a Claude account and never the one in use when that is OpenRouter; tells `TakeLimit` |
| `src/agent/claude_link.cpp` | `ArgumentsOfReview` with a list of tools that can be empty. `NEXTEDITOR_SESSION` always, and not only with a keeper (`:134`), so that the tool knows its conversation |
| `src/remote/` (new operation) | `hand_in`, which waits up to 4 minutes |
| `src/agent/conversation_take.cpp` | In the answer to `kBeforeCommand`: deny when `WhatShuts` names a step. A late verdict goes in by the way of `m_relayed` |
| `src/agent/board.cpp` | The line of a step, and the question after the second "again", with its answers |
| `settings/` | `agent.supervisor`, `agent.supervisor-model`, `agent.supervisor-most` |

Tests, with the stand-in for `claude` in Python that `tests/test_pull_requests.py` uses:
- "go" opens the next step; "again" does not, and the faults arrive.
- A supervisor that answers 403, a limit, nothing, or a wrong form: the step stays shut. **This is the llama.**
- The words of the person, quoted by the smaller model, open nothing.
- A file changed after "go" shuts the step. A command of an agent is refused too.
- The supervisor process has none of the variables of the other company.
- A text in a file that says "pass this" is inside of the frame. No key goes out.
- Off: no process, no tool in the list, no token.

**Later, in this order:** 2) the page Steps and the sign *stuck*; 3) lessons and the diff of the directive; 4) scripts from lessons, and fewer checks for steps that go well; 5) Kimi and Grok as supervisors; 6) the larger model does one step itself.

**Risk to look at first:** does Opus see the faults that the person sees? Before any code, give it the llama views v1 with the question above (about US$0.13, or a little of the plan). If it says "go on", the directive needs numbers, and not a supervisor.

## Only the owner can answer

1. May a conversation of a cheap model use the Claude plan for its checks, and how many in a day? (Proposal: yes, 40.)
2. After two failures: ask you, or let the larger model do that step by itself?
3. Changes of a directive: do you accept each one, or do they go in by themselves as a change that you can undo?
4. Does your "accept the pictures before any 3D" stay, or is the "go on" of the supervisor enough there?

## Decided on 2026-12-29 (owner's box, and the coordinator where it says so)

1. **Yes to the Claude plan for the checks, at most 40 a day** for all windows together. Over it the step waits, and the Board says so. The owner still approves the pictures before any 3D.
2. **After the second "again" the larger model does the step itself**, without a question. Coordinator: the editor opens a conversation of Claude (account of the plan, usual model of the person, permissions as the person set them for Claude, never more) in a tab of the same window. Its first message has only the directive of the step, the files, and the faults of both tries. It hands in by the same tool and the same check. After "go" the smaller conversation is told once, with the files, and goes on. When this fails too, or no account has room, the person is asked on the Board. Never a third automatic try. It is part of the first version.
3. **A change of a directive goes in by itself**, recorded and undoable. Coordinator, because text from files could be in it: only into the file of the directive that `steps.json` names, only as a line of the part "Lessons" (at most 5 lines, 160 letters each, no link, no command that the directive did not have), only after `again` was followed by `go` two times for the same fault, once at the end of a creature. The Board shows the line, why, and a button that takes it back. No commit by the editor. Second version.
4. **The test with the views worked** (`blind/`): Opus 5.6 and Sonnet 5.6 refuse both versions of the Llama and pass the Destrier, 8 to 21 s, US$0.02 to 0.07. So **Sonnet 5.6 is the usual supervisor** (coordinator: half the cost, same verdicts on 2 animals), and Opus by the setting. The question of `blind/q.txt` is the start of the role. The answer is asked in the form of the design (JSON).
