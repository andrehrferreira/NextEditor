# Learning and memory

How a project gets better at the work it repeats, and how NextEditor carries that. The method comes from a large asset-production project that uses it every day; the [rulebook](https://www.npmjs.com/package/@hivehub/rulebook) (read here at 8.0.0) already does most of it. The editor does not do any of it a second time: it **installs** the rulebook where it is missing, **calls** it, and **shows** what it wrote.

## The method

```
request ─► brief of that kind of work ─► work ─► checks ─► result
              ▲                                              │
              │                              corrected ◄─────┴─────► accepted
              │                                  │                      │
              │                       lesson: cause, fix, check     reference to start from
              │                                  │
              └── skill ◄── seen 2 times ◄───────┘
                    │
                    └── came back although the skill teaches it ─► test, script or hook
```

| Part | What it is |
|------|------------|
| **Lesson** | One file for one mistake that was really made: symptom, cause, fix, check, limit. Its head says the kind of work, whether the cause is confirmed or a guess, whether the fix was seen working, how many times it came back, and whether it still holds |
| **Technique** | A kind of work that comes back: a release, a migration, a stage of production. It gathers its lessons, its accepted results and, in time, one skill |
| **Brief before the work** | Only the technique at hand is read: its skill, the results to start from, the open lessons with their checks |
| **Capture after a correction** | The agent writes the lesson without being asked. The file has to exist; "nothing new, because ..." is an answer too |
| **Same mistake again** | The count of the old lesson goes up; no second file |
| **Promotion** | At two, the lesson goes into the skill of its technique. When it comes back after that, words are not enough: its check becomes a test, a script or a hook |
| **Checks by stage** | One page per stage lists the checks of its lessons, the cheap ones first |
| **Session journal** | What was asked, which agent did it, what is open and what has to stay true, so that another session can go on |
| **Rules of the person** | How they work in every project, in one file of their own; a rule of a project wins over it |
| **Memory** | Decisions with their reason, patterns and mistakes to avoid. It lies in the project, never only in the account of one AI, because the next account would not see it |

## Who does what

| Part | Rulebook 8.0.0 | Only in that project | NextEditor |
|------|----------------|----------------------|------------|
| Lessons and references | `rulebook learn`, `.rulebook/learnings/`; reads the project's own folders named in `learning.lessons` | A richer head: stages, archetypes, state of cause and fix, cost of each check, sources | Lists both, those that came back first, with a search and the text |
| Brief | `rulebook learn brief <technique>` | | Shows it on the page |
| The right brief at the right moment | Hook of Claude Code: a request that names a technique, or one of its other names in `learning.words`, brings its lessons along, once per session | | Runs the same hook for the AIs that have none |
| Asking for what was not written down | Hook at the end of a turn, once for each debt | | Nothing yet for other AIs, see [Open](#open) |
| Promotion | `rulebook learn promote <id> skill` | | Shows what is in a skill and what came back |
| Checks by stage | The check of each lesson, in the brief | Pages of checks by stage, and pages by kind of piece, written by hand | Nothing: they are pages of the project |
| Search in all lessons | | A catalogue script, which also checks the heads | The search of the page |
| Journal, open requests, hand-over | `rulebook session`, `.rulebook/sessions/` | A register of open corrections for each piece, so that no session shows an old version | Uses the journal for every AI |
| Rules of the person | `rulebook operator`, `~/.claude/operator.md` | | Sends them to every AI and shows them |
| Decisions, knowledge | `.rulebook/decisions/`, `.rulebook/knowledge/` | | Shows them |
| Shared lessons | Reminds when ten lessons did not reach the shared place (`learning.consolidate`) | A public repository inside the project holds everything that serves others, in neutral words; a check before each commit looks for private names; one source of each skill, copied by a script | Nothing |
| Guards | A guard of the task files, rules against schedules of the system | Hooks for the rules that words did not hold | Nothing: the hooks of a project belong to it |
| Directives for every model | `CLAUDE.md`, `AGENTS.md`, a block for Codex in `AGENTS.override.md` | A loader that puts both files before every outside model | The same, natively |

What is only in that project and would serve others belongs in the rulebook, not here.

## In the editor

All of it is in `src/rulebook/`.

| File | Does |
|------|------|
| `rulebook_program.*` | Finds the program, looks at a folder, installs, asks, and makes the brief for an AI. No window; everything takes time, so it runs on another thread |
| `rulebook.*` | `Rulebook`: the state of the open folder, the setting, the messages and the question |
| `lessons.*` | Reads lessons, references, decisions and knowledge from their files |
| `editor_learning.*` | `LearningEditor`: the page |

The page reads the files, because `rulebook learn list` has no JSON and leaves out the lessons in the project's own folders. Techniques and briefs come from the program: which lesson belongs to which technique is its decision.

### Installing

Setting `rulebook.install`: `Always` (default), `Ask`, `Never`. When a folder opens without `.rulebook/rulebook.json`:

```
rulebook init --yes --lean --no-typesafe        in the folder, started with node and without a shell
```

| Option | Why |
|--------|-----|
| `--yes` | No question; languages come from what it detects |
| `--lean` | `AGENTS.md` is a short index |
| `--no-typesafe` | Otherwise it installs a plugin of an outside service for the whole computer |

**Permissions.** Without an answer of its own, `init --yes` allows every command and every edit to the agents of the folder (`permissions.autoApprove`). Opening a folder must not do that, so the editor writes `{"permissions": {"autoApprove": false}}` to `rulebook.json` first, and `init` keeps it. Whoever wants it changes that line and runs `rulebook update`. Even then it allows `Read`, `Glob`, `Grep`, `Agent`, `WebFetch`, `WebSearch` and `TodoWrite`, and turns on the agent teams of Claude Code (`env.CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS`). Nobody asked for those either, so after `init` the editor puts the `permissions` and that variable of `.claude/settings.json` back as they were (or removes them, when there were none); only the `deny` rules that it adds stay. Its MCP server stays: `init` adds it to `.mcp.json` whenever the computer has a `~/.claude` folder, beside the servers that are there already.

**Cut off.** `init` ends together with the editor, also when that is killed. So a note in `rulebook-installs` of the store has the folder and its `.claude/settings.json` of before, until the permissions are back. An editor that starts, in any folder, finishes the notes that no window holds, before its agents start: it takes out the rules for a whole tool (`Read(*)`, `WebSearch`) in `permissions.allow`, `acceptEdits` and the agent teams when they were not there before, leaves every other change of the person, and moves `rulebook.json` to `rulebook.json.cut-off`, so that the folder counts as not installed. A rule for a whole tool that the person added in between looks the same and goes too. The question about trust does not protect here: it is about a folder, once, and not about what its settings say.

**Never** in: the home folder of the person or one above it, a whole drive, a folder that cannot be written, a folder inside a repository whose root has it already. The program is never taken from the open folder.

What 8.0.0 writes:

| File | When it exists already |
|------|------------------------|
| `CLAUDE.md` | With a rulebook block, only the block changes. Without one, **its whole text moves to `AGENTS.override.md`**, which the new `CLAUDE.md` imports; a copy goes to `.rulebook/backup/` |
| `AGENTS.md` | The block goes on top and the text stays; a copy is left beside it |
| `AGENTS.override.md` | A block for Codex goes on top and the text stays |
| `CLAUDE.local.md` | Left as it is |
| `.gitignore` | Lines are added. Some are general (`lib/`, `dist/`, `temp/`), by language |
| `.claude/settings.json` | Its hooks and `deny` rules are added to what is there; the other permissions stay as they were |
| `.mcp.json` | Its server `rulebook` is added; the other servers stay |
| `.claude/hooks/`, `.claude/rules/`, `.claude/skills/analysis`, `.claude/skills/spec` | Its own files; an edited skill is kept |
| `.rulebook/` | Settings, specs, plans |
| `.github/workflows/` | A spelling check, and tests and lint for the languages that it finds. Existing files stay. There is no option to leave them out |

It can still lose text in four cases, all seen in its source, so the editor refuses first, writes nothing and says which file it is:

1. `.mcp.json` or `.claude/settings.json` that is not plain JSON (a comment, a byte order mark): it starts again from an empty one.
2. A text file that is not UTF-8: its letters are replaced.
3. A `CLAUDE.md` without the block when `AGENTS.override.md` already took one before: only the backup would have it.
4. A `.rulebook` that is a file, from a very old version.

After it, one message lists the new and the changed files. Without the program, the message is how to get it (`npm install -g @hivehub/rulebook`); the editor installs no package.

### An AI without hooks

Claude Code reads `CLAUDE.md` and runs the hooks by itself. For the others, `AgentBrief` gives the text to put before the message of the person:

| Message | Gets |
|---------|------|
| First | `AGENTS.md` and `AGENTS.override.md` (left out for an AI that reads them), the rules of the person, the techniques of the project, the name of the conversation in the journal |
| Every one | The lessons of the techniques that it names, once per conversation, and what is open or was not written down |

It runs the hook of the rulebook (`hook-main.js session`) with the events `SessionStart` and `UserPromptSubmit`, as Claude Code does. So the choice of lessons and the journal are the same for every AI, and a conversation that moves from one provider to another keeps its name there. The directives are read from the files, because the program has no command that prints them. `Conversation` runs `AgentBrief` asynchronously before sending the message and wraps any non-empty result in `<system-reminder>`, while `ProviderSpec::readsAgentsFile` marks providers (`codex`, `opencode`) that read `AGENTS.md` themselves.

## The notes of Claude Code

Claude Code writes notes about a project by itself (auto memory) into the folder of the account, so another account knew nothing of them. The editor gives all accounts of Claude the same folder, `claude-memory/<project>/notes` in its own store, through the setting `autoMemoryDirectory` of the process that it starts (`src/agent/shared_memory.*`, setting `agent.share-memory`).

- **First start:** the notes of each account are copied there. Two different notes with one name both stay, the second as `name.Account.md`, and its line in the index says so. Nothing in the folders of the accounts is changed.
- **Later:** a new note that a terminal wrote into the folder of an account comes along at the next start. A later change of a note that came already does not. A note that Claude took away does not come back: `taken.json` says what each account gave.
- **The same project** is what Claude Code takes for one: the repository, with its subfolders and worktrees.
- **Left as it is:** when the person or the project chose a folder in the settings of Claude Code, for a review of a pull request, and for an account of another service such as OpenRouter. That one has its own notes, because these would go to another company.
- **Cost:** no request of its own. The index was in each conversation before too, and now it has the lines of all accounts. Claude Code loads 200 lines or 25 KB of it; the copy fills at most 180 lines and 22,000 bytes, about 6 thousand tokens by 3.5 letters for each, and the rest goes to `more-of-the-index.md`, which is read only when Claude opens it. An open conversation writes its cache once more at the first start after the change.

## Checked

`python -m unittest test_shared_memory.py`, with accounts of the test: the same folder for two accounts, both of two different notes, a note taken away, two windows at once, a full index, a worktree, accents, and who keeps their own.

`python -m unittest test_rulebook.py` in `tests/`, with the real program: the places that are refused, the text of the person in every file that exists already, the list of files, the MCP server, the permissions and the agent teams that are not given, the files that would be lost, the order of the lessons, and the brief of an AI without hooks.

## Open

- The page and the question need the window: their check comes with the first build that opens.
- Other AIs do not send the events of the end of a turn, of agents and of the end of a session. The link of each provider (`phase4_agent-providers`) has to, or their journal has only the requests.
- Better solved in the rulebook: an option without workflows, JSON from `learn list` and `learn brief`, and no fresh start over a file that it cannot read.
