# Roadmap

Each phase ends with something that can be used. The checklists live in `.rulebook/tasks/`, one folder per task.

| Phase | Result | Tasks |
|-------|--------|-------|
| **1. Base** | A window like VS Code that opens a folder, edits, runs a terminal and talks to Claude | `phase1_workbench-base` |
| **2. Restart** | Update and reopen without losing anything, the rulebook in every folder, and mods in Python that change the editor while it runs | `phase2_update-and-reopen`, `phase2_learning-and-rulebook`, `phase2_native-python-mods` |
| **3. Daily work** | Enough to leave VS Code | `phase3_code-editor`, `phase3_explorer-and-search`, `phase3_git-and-diff` |
| **4. Any AI** | Other AIs, accounts of each, and a switch that keeps the context | `phase4_agent-providers`, `phase4_mcp-and-plugins`, `phase4_host-base`, `phase4_assistant`, `phase4_ai-services`, `phase4_model-by-task` |
| **5. Deeper** | Language servers, editor groups, processes that survive a restart, pull requests that are reviewed and merged from the editor | `phase5_language-servers`, `phase5_editor-groups`, `phase5_surviving-processes`, `phase5_pull-requests` |
| **6. Public** | First public release | `phase6_first-release` |

Phase 2 comes this early on purpose: from there on, the editor is built from inside itself.

## The way to 1.0

Decided by the owner on 2026-12-31: 1.0 has every open task, also the assistant and the language servers. **0.9.0 comes before it as a rehearsal**, because an update from the internet can only be proven with two published versions. The owner says yes to each publication.

| Step | What | Open tasks |
|---|---|---|
| 1. New parts | Language servers; the assistant with its bar and voice; the editor finds, checks and installs a new release | `phase5_language-servers`, `phase4_assistant`, `phase6_first-release` 1.3, `phase6_release-msi` 1.6 |
| 2. Finish | Lessons and the page Steps; the way up to a stronger model; the same MCP servers for every provider; the local address for programs; a restart that loses no draft; storage page | `phase4_supervisor`, `phase4_model-by-task`, `phase4_mcp-and-plugins`, `phase4_ai-services`, `phase5_surviving-processes` |
| 3. By hand with the owner | Higgsfield, Rodin and the image of Codex; Gemini and OpenCode; Kimi and Grok, which the owner paused; look at the accounts page, workspaces and storage | `phase4_ai-services` 1.11, `phase4_agent-providers`, `phase4_supervisor` 1.6 and 1.10 |
| 4. 0.9.0, before the steps above are done (the owner, 2026-12-31: it brings what is ready, and the rest comes by the button Upgrade) | Full suite, speed against VS Code on a computer at rest, tag, draft, install as a new person | `phase6_first-release`, `phase6_release-msi` |
| 5. 1.0.0 | What 0.9.0 showed is corrected, and 1.0.0 reaches it as an update | |
