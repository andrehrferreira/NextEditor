"""What a mod has of the editor. All of it is explained in docs/specs/mods.md.

    import editor
    from editor import ui

    def draw():
        if ui.button("Say hello"):
            editor.log("Hello")

    editor.panel("Hello", draw)

A mod runs inside of the editor, on the thread of the window. Saving its file runs it again and takes back all that the
version of before added. What takes long goes into a thread, which can print but cannot use this module.
"""
import _editor
from _editor import Error

from . import ui

__all__ = ["Document", "Error", "agents", "call", "command", "document", "log", "on", "panel", "theme", "ui", "warn"]


def command(id, title, run, board=False):
    """Adds a command to the palette. `run` is a function without arguments. With `board` it is also a button on the board."""
    _editor.command(id, title, run, board)


def panel(title, draw, floating=False):
    """Adds a panel. `draw` runs in every frame while the panel is on the screen.

    It is a tab as the others, which opens beside the conversation and comes back where the person left it. With
    `floating` it is a small window over the others.
    """
    _editor.panel(title, draw, floating)


def on(event, run):
    """Calls `run` when something happens.

    "frame"       no arguments, in every frame, to draw over the window
    "open"        path, a file was opened in a tab
    "close"       path, its tab was closed
    "save"        path, a file was saved in the editor
    "document"    path of the file in front, or None
    "selection"   path, its cursor, selection or text changed
    "unload"      no arguments, this version of the mod ends
    """
    _editor.on(event, run)


def call(operation, then=None, **parameters):
    """Does an operation of the editor, one of 'nexteditor --operations', and returns its answer.

    Some take several frames, such as "files". They give the answer to the function `then`, and call returns None.
    """
    return _editor.call(operation, parameters, then)


def log(*values):
    """Writes to the Output. print does the same."""
    _editor.log("info", " ".join(map(str, values)))


def warn(*values):
    """Writes a warning to the Output."""
    _editor.log("warning", " ".join(map(str, values)))


class Document:
    """A file of text that is open in a tab, as it is on the screen. Each change is one step of undo."""

    def __init__(self, path):
        self.path = path

    @property
    def text(self):
        return _editor.read(self.path, "text")

    @text.setter
    def text(self, text):
        call("change_code", path=self.path, text=text)

    @property
    def selection(self):
        """The selected text. What is written to it takes its place, or goes in at the cursor when nothing is selected."""
        return _editor.read(self.path, "selection")

    @selection.setter
    def selection(self, text):
        _editor.change(self.path, "selection", text)

    @property
    def cursor(self):
        """Line and column, from 1."""
        return _editor.read(self.path, "cursor")

    @cursor.setter
    def cursor(self, place):
        _editor.change(self.path, "cursor", place)

    @property
    def anchor(self):
        """Where the selection began. It is the same as the cursor when nothing is selected."""
        return _editor.read(self.path, "anchor")

    @anchor.setter
    def anchor(self, place):
        _editor.change(self.path, "anchor", place)

    @property
    def revision(self):
        """A number that changes with the text, so that a mod reads the text only then."""
        return _editor.read(self.path, "revision")

    @property
    def language(self):
        return _editor.read(self.path, "language")


def document():
    """The file of text in front, or None."""
    path = _editor.front()
    return None if path is None else Document(path)


def agents():
    """The conversations of the window and their agents, as the column Work shows them. A mod can only read it.

    [{"title", "session", "state", "active", "agents": [{"name", "kind", "description", "state", "doing", "since", "input",
    "output", "cache"}]}]. The state of an agent is "working", "done", "failed", "stopped" or "ended" (nobody told how), `since` is the time.time() from
    which it is so, and the last three are tokens. Ask again only when `agents_revision` is another number.
    """
    return _editor.agents()


class _Theme:
    """The colors of the editor by name. The ones that a mod changes go back when it ends."""

    def __getitem__(self, name):
        return _editor.color(name)

    def __setitem__(self, name, color):
        _editor.set_color(name, color)

    def __delitem__(self, name):
        _editor.set_color(name, None)

    def __iter__(self):
        return iter(_editor.colors())

    def __len__(self):
        return len(_editor.colors())


theme = _Theme()


def __getattr__(name):
    # These depend on the mod that asks and on what is open.
    if name == "state":
        return _editor.memory()
    if name == "folder":
        return _editor.folder()
    if name == "agents_revision":
        return _editor.agents_revision()
    raise AttributeError(f"module 'editor' has no attribute {name!r}")
