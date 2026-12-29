## 1. Implementation
- [ ] 1.1 MCP page: list, add, remove, turn off, state of each server — open: the chat lists the servers, with state, turn off and connect again; missing add and remove
- [ ] 1.2 The same MCP servers given to every provider
- [ ] 1.3 Plugins: add from a folder or from GitHub, update, remove, permissions — open: folder, .zip, GitHub, remove and permission are there (AddPluginTest); an update is only adding the address again, nothing tells of a new version
- [ ] 1.4 Plugin API: commands, panels, status bar, editor events — open: commands and panels are there (PluginRunTest); missing status bar and events, which only mods have (editor.on)
- [ ] 1.5 Guide to write a plugin — open: only the template of New plugin and the spec of mods
- [ ] 1.6 Tests — open: test_plugins covers what is there

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
