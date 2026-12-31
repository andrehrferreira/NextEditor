# Push of a project with its submodules

## Goal

One press, or one request to Claude, sends the project and all its submodules, also those inside of others. A submodule goes before the repository that names its commit, so that nobody gets a project with a commit that no server has.

## What the person sees

| Where | What |
|-------|------|
| **Push** in the Source Control | Each repository with commits to send, how many, and where they go. A submodule with files that are not committed is there too |
| **Push All (n)** | Sends these *n* commits. While it runs the button is **Stop Push** |
| Command palette | **Git: Push All** and **Git: Stop Push** |
| Claude | The tool `push_all`. The person is asked before it, also in the mode that edits alone, and the question says that a push cannot be taken back. In the plan mode it does not go |
| The end | A message with the names: `2 repositories sent, 2 not. Sent: tools/shapes, core. Not sent: tools, folder` |

When something did not go, the page keeps the whole result: those that went with a green check and the number of commits, and those that did not in red with the reason. The rows of those that went leave when the rest went too.

## Rules

- **Order.** The deepest submodules first, the project last.
- **A submodule that cannot go holds back every repository around it**, up to the project. The others go on.
- **What went stays.** Git cannot take back a push, so there is no "all or nothing". After the cause is gone, Push All sends the rest.
- **Only commits.** What is not committed is listed in the answer to Claude, and never committed by the push.
- **Never with force and never without the hooks**, whatever the repository has in `remote.<name>.push`. The hooks may take hours: there is no limit of time. Git connects before they run, so ssh says something every 30 seconds, or the server would close the quiet connection. An ssh of another maker and `GIT_SSH_COMMAND` stay as they are.
- **Nothing is guessed.** These are not sent, and the reason says what to do: a branch without an upstream, commits outside of a branch, no remote, and a remote with commits that are not here.
- **One question for the key.** With no answer to it, the other repositories do not ask again.
- **GitHub without a login for https** goes by ssh for that push. The configuration of the repository does not change.

## For the agents

| Operation | Does |
|-----------|------|
| `push_all` | Pushes. With `rehearsal` the remotes only say what they would take, but the hooks run |
| `push_state` | Waits for the push that runs, or tells what there is to send. When git does not finish its look in time, `problem` says so and `last` still has the last push |

`push_all` answers while the push still runs when the hooks take longer than `remote.patience`, and `push_state` goes on from there. Claude Code does not know that a rule about `git push` is also about this tool, so the editor reads the rules: one that denies `git push` denies `push_all`, and one that asks refuses it until `mcp__nexteditor__push_all` is in the same list.

The editor tells Claude to use `push_all` for a push. A `git push` that Claude runs in a shell sends one repository, as always.

## Limits

- Submodules are those of `.gitmodules` that are on the disk. Repositories that are only side by side in a folder, or inside of another without being its submodule, are not found.
- What there is to send is counted from what this computer knows of the remotes, without a fetch. News on a remote is found by the push, which is then refused.

## Checks

`tests/test_push_all.py` pushes with the real git to repositories in the folder of the test. The server for https and the one for ssh are small programs on this computer.
