# NextEditor on Linux

## Why
The editor builds and runs only on Windows. 85 of its 132 sources already compile for Linux without a change, and Direct3D and the
Windows API stay behind clean interfaces, so a second system costs little. The first target is Ubuntu 24.04, x86_64, on X11 or
XWayland.

## What Changes
- `zig build` on Linux makes `nexteditor`: the window, files, search, terminal, git, pull requests, the chat with Claude Code, plugins,
  and the tools that agents and scripts use to control the editor.
- `scripts/install_linux.sh` builds it, installs it for the current user, and adds the entry in the menu of applications and the
  command `next`.
- The continuous integration builds and tests it on Ubuntu.
- On Windows the editor works as before. Two things that both systems share change there too: a program is looked for only in the
  folders of `PATH`, never in the current folder, and a push that goes by ssh for lack of a login no longer has the address in its
  command line.

## Not in this task
Each of these is absent on Linux, is not offered there, and is listed in `docs/linux.md`: mods, the vault of SSH
passphrases (the agent of the desktop does it), nexthost, updates from a build, the ceilings of processor, memory and programs for the
agents, and packages such as .deb.
