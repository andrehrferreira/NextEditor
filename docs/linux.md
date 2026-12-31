# NextEditor on Linux

The first target is Ubuntu 24.04 on x86_64, in a session of X11, or of Wayland through XWayland. Other distributions with GLFW 3.3, OpenGL 3.3, xcb and libcurl should work, and nobody has tried them yet.

## Install

```sh
sudo apt install git
git clone https://github.com/andrehrferreira/nexteditor.git
cd nexteditor
scripts/install_linux.sh
```

The script shows the packages of the system that are missing and asks before it installs them with `sudo apt-get`. Without a Zig 0.15.2 in the PATH, it downloads that one into `.tools` of the clone and checks it. The editor itself stays inside of your home, and `scripts/install_linux.sh --uninstall` takes it back, without your settings.

| What | Where |
|---|---|
| Editor | `~/.local/share/nexteditor` |
| Entry in the menu of applications | `~/.local/share/applications/nexteditor.desktop` |
| Command `next` | `~/.local/bin/next` |
| Settings, sessions and plugins | `$XDG_CONFIG_HOME/NextEditor`, or `~/.config/NextEditor` |

To update, run `git pull` and the script again. The editor that is open goes on with the old build until you close it.

## What is not there yet

| On Windows | On Linux |
|---|---|
| Mods | Not loaded, and not shown in Plugins. Plugins, which run in their own process, work |
| Vault for the passphrases of SSH keys | The agent of the desktop, such as the one of GNOME, keeps them |
| Restart to update, and the button **Upgrade** for a newer release | Run `scripts/install_linux.sh` again |
| Ceilings of processor, memory and programs for the agents, and the lower one while nobody is at the computer | The agents have no ceiling |
| All that an agent started ends with the editor | What it put in a session of its own, as with `setsid`, goes on. When the editor is killed, only the agent itself is told to end. A language server is the same |
| Restart Editor for every window | Only the window where you ask |
| Import of the terminal from the settings of VS Code | The other settings come, the profile of the terminal does not |
| Pictures of WebP, TIFF and SVG | The tab says that they are not shown. PNG, JPEG, GIF, BMP and ICO are |
| Emoji in the colours of Windows | Those of the font Noto Color Emoji, which comes with Ubuntu. A font that keeps them as shapes and not as pictures, as some other distributions have, is not read, and they stay `?` |
| Guard of the computer | Not there, and not shown in the settings |
| Claude Code and the terminals go on through a restart (`keep.programs`) | They end with the window, as they need the program nexthost, which is not built. The setting is not shown |
| Report of a window that hangs, and the recorder that tells what ran before | The desktop asks about such a window. An editor that breaks still writes its report |
| Tools for the agents in Chrome, other models of OpenRouter, AI Services with the keys of `.env` files | Not there, as they need the programs nextbrowser and nexthost, which are not built |
| Bar of the assistant, with its voice | Not there, and not shown in the settings. It needs nexthost too |
| A double click on a `.next-workspace` opens the project | Run `next name.next-workspace`. The files work the same |
| **Move** in Settings, Storage, takes each folder that git ignores | A link stands in the place of the folder, and git takes it for a file. A pattern with a `/` at its end, such as `out/`, does not ignore that one, and the move is put back: write `out`. A folder with links inside, such as `node_modules`, is refused as on Windows, and on Linux npm makes such links |
| A ready zip and an installer | Not made yet |

## For who changes the code

`src/x_linux.cpp` takes the place of `src/x.cpp` in the build for Linux, behind the same header, and `sources` in [`build.zig`](../build.zig) chooses it. A source for both systems has no `#ifdef`: what differs is a function of `src/platform/`, and the smallest of those are in `places.h`.

To build by hand, install the packages at the top of [`scripts/install_linux.sh`](../scripts/install_linux.sh) and run `zig build`. The tests need a screen. Without one, `xvfb-run` makes it:

```sh
zig build
xvfb-run -a python3 scripts/test.py
```

What only Windows has is skipped there, through `on_windows` of `tests/editor.py`.

Some tests count columns, signs and pixels, so they need the fonts of an Ubuntu with a desktop. A server or a container gets them with `sudo apt install fonts-noto-core fonts-noto-color-emoji fonts-ubuntu fonts-freefont-ttf`.
