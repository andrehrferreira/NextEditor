# Workspace files

## Goal

One file beside a project opens it: a double click in the Explorer of Windows is enough. The person has such files from VS Code, and they open the project here too.

## The file

`<name>.next-workspace` is JSON in the shape that VS Code has, comments included:

```json
{
    "folders": [{"path": "UzPainter"}],
    "settings": {"code.text-size": 15}
}
```

| Part | Meaning |
|------|---------|
| `folders` | The project. A path counts from the folder of the file, or is whole |
| `settings` | Settings of the editor that count for this project only. The names are those of the tooltips in Settings |

## What the person sees

| Where | What |
|-------|------|
| Double click on a `.next-workspace` in the Explorer | Opens the project. When a window has it already, that window comes to the front |
| **Open with NextEditor**, a drop on the window, `next <file>`, **Open File...** | The same, for `.next-workspace` and `.code-workspace` |
| File > **Open Workspace...** | Asks for such a file and opens its project in the place of this one |
| File > **Save Workspace As...** | Proposes the name of the project, in the folder above it. The settings of the workspace file in use go along |
| Click on such a file in the tree | Shows its text, with **Open Project** above it. The menu of the right button has it too |
| A file that cannot be used | Says why: the folder that is missing, or what is wrong in the JSON. The window that is open stays |

A `.code-workspace` stays with VS Code in the Explorer: only its menu has NextEditor.

## Several folders

A window has one folder. A file with several opens the first one, and a notice names the others. Several folders in one window is a later step.

## Settings

They go through the layers that exist. The later one wins: default, user, **workspace file**, `.nexteditor/settings.json` of the project, `--set`.

- The file is read when the window opens. The project remembers its last workspace file in its session, so the values are there again after a restart, and when the project opens from Open Recent. The file that is gone, cannot be read or names another folder first is forgotten, and the log says so.
- The editor writes to such a file only with Save Workspace As. A change in Settings goes to the user or to the folder, as before.
- The settings of VS Code in a `.code-workspace` go through the translation of Import Settings from VS Code. Only those that are in the file count, and those without an equivalent are left out. Its theme is not taken, because a theme here is a mod.

## Safety

Such a file can come from somebody else.

- A setting that counts only from the user (`userOnly` in `settings/editor-default.json`), such as what an agent may do, is ignored. The log has one line for each.
- Opening a file runs nothing, and other parts of it, such as `tasks` and `launch` of VS Code, are not read.
- It gives no trust. An agent asks about the folder as ever.

## Windows

- `.next-workspace` is a file type for the current user, `NextEditor.Workspace` in `HKCU\Software\Classes`, with the icon of the editor. `--register` and the question at the start write it together with "Open with NextEditor", and `--unregister` takes it out.
- Who registered an older version gets the type when the new one opens, because the yes was for the same. Who said Never does not.

## Cost

No tokens: nothing here talks to a model or writes to a conversation.

## Where it is

| What | Where |
|------|-------|
| Reading and writing the file | `src/settings/workspace_file.cpp` |
| Layer of the values | `Settings::TakeWorkspace`, `src/settings/settings.cpp` |
| Translation from VS Code | `src/settings/vscode_import.cpp` |
| File type | `src/platform/file_types.cpp` |
| Tests | `tests/test_workspace_files.py` |
