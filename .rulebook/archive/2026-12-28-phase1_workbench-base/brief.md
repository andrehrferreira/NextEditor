# Brief for the agents of phase 1

NextEditor: a native editor that looks like VS Code (C++23, Dear ImGui, Direct3D 11, Zig). Read `docs/architecture.md`
and `docs/decisions/0002-fixed-workbench.md`. The code in `src/` was copied from the editor of the game engine UzEngine and
does **not compile yet**: it still knows scenes, entities, games, projects, assets and Lua. Your part is to make your folders
compile and work in a general code editor. The operator wants the basic version working as soon as possible, because the
project will be built inside it: remove what is of the engine, keep what works, add nothing that nobody asked for.

## Contracts, already written. Do not change them; if one is wrong, say so in your report
- `src/app/app.h` (App, Document, Panels, LogLevel, BottomTab, SideView), `src/app/editor.h` (Editor), `src/app/panels.h`,
  `src/git/git.h`. The old `App` is gone. What replaced what:
  - `app.info` → `app.HasFolder()`; `app.info->folder` → `app.folder`; `app.info->name` → `app.ProjectName()`. An editor
    without a folder works too.
  - `app.EngineFile("editor/python/x")` → `app.ProgramFile("python/x")`; `app.project.ReadText` → `app.ReadText`.
  - `app.OpenScript` → `app.OpenText`; `app.scriptErrors`, `app.scene`, `app.game`, `app.importer`, `app.jobs`, `app.assets` → gone.
  - `ActiveDocument()` and `ActiveEditor()` give a **pointer that can be null** (no tab open). `activeDocument` is `size_t`.
  - After a document wrote its file: `app.FileSaved(path)`.
- `Editor::Draw` draws **inside the window that is already open** and fills it: no `BeginPanel`, no `ImGui::Begin`, no docking,
  no `BuildLayout`. What used to be panels beside the document become child windows (columns) inside it.
- `ui/blocks.h`, `agent/agent_place.h`, `app/studies.h`, `ui/welcome.h` no longer exist.
- The agent has two places: the column at the right (`app.panels.agent`) and the document `kAgentDocument` in the middle.
- Settings have two layers: the user (`SettingLayer::Editor`) and the open folder (`SettingLayer::Project`,
  `<folder>/.nexteditor/settings.json`). There is no .uzproject.
- Commands (`src/app/commands.h`, the operator's main session writes the .cpp): ids in use are file.open-folder, file.open,
  file.save, file.save-all, file.close, file.reopen, file.exit, edit.undo, edit.redo, view.files, view.commands, view.side,
  view.bottom, tools.agent, side.files, side.search, side.changes, panel.problems, panel.output, panel.terminal,
  tools.plugins, tools.settings, tools.reports, agent.focus, agent.new, agent.mention, agent.fix, agent.window.

## How to work
- Work only in `f:\NextEditor`, only in the files of your part. Others work at the same time in the other folders: never undo or
  "fix" what is not yours. If a header of another part does not compile yet, go on and check again later.
- Original for reference, **read only**: `G:\UzmiGames\UzEngine\editor`. Change nothing there.
- Forbidden: temporary folders, worktrees, copies of the repository, `git stash/reset/checkout/clean/commit`, schedulers, Lua.
- Check types with `bash scripts/check.sh src/<folder>/<file>.cpp ...` (warnings are errors). Your part is done when all your
  files pass it.
- Style: match the code around you: short comments in simple English, no TODO, no stub, no dead code. Texts on the screen in
  English, short, as VS Code says them. No word of the engine may remain in your files (`uz`, UzEngine, UzmiGames, scene,
  entity, Lua, game) unless it is really about something else: search for them at the end.
- Nothing personal (names of accounts, e-mails, paths of the operator) goes into a file.
- Report in at most 25 lines: what works, files added or deleted, setting ids that your code reads, checks you ran with their
  result, and what is still open. Questions for the operator go in the report; do not ask them yourself.
