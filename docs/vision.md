# Vision

## The problem

The author works all day in VS Code with several Claude Code tabs open. VS Code is written in TypeScript and runs on a browser engine. With many agent tabs it becomes too slow to use well.

The same agent support was later written in C++ inside the editor of UzEngine, a game engine by the same author. The difference in speed and quality was large enough to ask for a full editor made that way.

## The goal

A native code editor that replaces VS Code in the author's daily work:

1. **Looks and works like VS Code.** Same places, same colours, same shortcuts. Nothing to learn again.
2. **Stays fast with many agent tabs.** This is the reason the project exists, so it is measured, not assumed.
3. **Agents are a native part**, at the level of the Claude Code extension.
4. **Many AIs and many accounts**, with a switch between them that keeps the conversation.
5. **A text editor at the level of Monaco**, editable and configurable.
6. **Git, Python and MCP built in**, and plugins that are easy to add.
7. **Easy to update.** The editor is used to build itself, so a restart brings everything back.

## What is left out

- A full VS Code clone. The basics come first and are done well; the rest comes when a real need appears.
- VS Code extensions. They need a browser engine and Node.js, which is what this project removes.
- macOS, for now.

## How success is measured

| Goal | Measure |
|------|---------|
| Replaces VS Code | The author works a full day in it without going back |
| Stays fast | Frame time and memory with 1, 5 and 10 agent tabs, compared with VS Code on the same computer |
| Restart costs nothing | Everything in [update-and-reopen](specs/update-and-reopen.md) comes back |
| Switching AI keeps the context | The next AI continues the open task without the person explaining it again |

No numbers have been measured yet. They are taken when the first version is in use.
