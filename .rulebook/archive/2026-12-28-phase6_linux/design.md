# Design

## One file beside the other
`x_linux.cpp` takes the place of `x.cpp` in the build for Linux (`sources` in `build.zig`), behind the same header. The file of Windows
stays as it is. A header keeps its interface; where it names a type of Windows, the type becomes an opaque one that both can use.
A source that is shared by both has no `#ifdef`: what differs goes to `platform/places.h` (variables, folders of the person, programs
in the PATH) or to another function of `platform/`.

Text for Windows that is `std::wstring` in a header (`variables`, `CommandLineOf`) stays so. On Linux it is changed to UTF-8 inside of
the `_linux.cpp`, through `std::filesystem::path`, which libc++ always reads as UTF-8 there.

## Window and graphics
GLFW 3.3 and OpenGL 3.3, with the backends of ImGui that are in `thirdparty/imgui/backends`. The window has no frame of the desktop, as on
Windows. The title bar moves it and the 6 pixels at its edges resize it through `_NET_WM_MOVERESIZE`, so the window manager does the
work and its snapping goes on working. A hidden window (`--hidden`) is a GLFW window that is never shown, with the clipboard in memory.
`Picture::view` and `LiveTexture::View` are the name of a texture of OpenGL. `Card()` never grows by itself, because a context of
GLFW is not reset. Dialogs of files are those of `zenity`, or of `kdialog` when there is no zenity. The bin is `gio trash`.

## Programs
`fork` and `exec` through `posix_spawn` or by hand, with every descriptor closed in the child but its three. Between `fork` and `exec`
only calls that are safe after a fork of a process with threads. `PR_SET_PDEATHSIG` ends a child with the editor; because it is sent
when the THREAD that forked ends, every child that must live with the editor is forked from one thread that lives as long as the
editor. A child that Kill ends with all that it started has a process group of its own. An error of `exec` comes back through a pipe
that closes on exec, so Start returns false for a program that does not run.
`void* process` in the interfaces is the process id on Linux.

## Terminal
`openpty`, a session of its own, `TIOCSWINSZ`, `TERM=xterm-256color`. The shells are those of `/etc/shells` that exist, the one of the
person first.

## Requests from other programs
A Unix socket for each editor, `NextEditor-<process>`, in `$XDG_RUNTIME_DIR/nexteditor`, or in `/tmp/nexteditor-<uid>` when that
variable is not there. The folder has mode 0700 and must belong to the user, or nothing opens. The process of the other side comes
from `SO_PEERCRED`, and one of another user is refused. The protocol is the same line of JSON. `python/nexteditor.py` finds the same
folder by the same rule. A socket whose process ended is removed by the next editor that sees it.

## Crashes
Signals `SIGSEGV`, `SIGBUS`, `SIGILL`, `SIGFPE`, `SIGABRT` on a stack of their own. The handler only does what is allowed in a signal
handler, and starts the same program with `--crash-report`, as on Windows. `crash.txt` has the same lines `What:` and `Where:`.

## Places
| What | Windows | Linux |
|---|---|---|
| Memory of the editor | `%APPDATA%\NextEditor` | `$XDG_CONFIG_HOME/NextEditor`, or `~/.config/NextEditor` |
| Installed editor | `app\current` of the clone | `~/.local/share/nexteditor` |
| Menu | shortcut in the Start menu | `~/.local/share/applications/nexteditor.desktop` |
| Command | `bin` in the PATH | link `~/.local/bin/next` |
