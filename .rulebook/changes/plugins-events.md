---
type: added
---
- **Events and status bar for plugins:** a plugin can act when a file is opened, closed, saved, brought to the front or written in, with `editor.on`, and say goodbye when it is turned off. It has to ask for that in `plugin.json`, and you see it before it runs. `editor.status` gives it one text in the status bar, which can answer a click. A plugin that is slow or silent, or that writes without an end, does not hold the window up.
