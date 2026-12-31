"""Runs one Python plugin for the editor.

The editor starts this file in a process of its own and talks to it by lines of text: fields split by tabs, with
\\t, \\n and \\\\ escaped. A plugin that fails or never answers ends here, and the editor goes on.
"""
import os
import sys
import traceback


def emit(*fields):
    text = "\t".join(str(field).replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n") for field in fields)
    sys.__stdout__.write(text + "\n")
    sys.__stdout__.flush()


def split(line):
    marks = {"t": "\t", "n": "\n", "\\": "\\"}
    fields, position = [""], 0
    while position < len(line):
        letter = line[position]
        if letter == "\t":
            fields.append("")
        elif letter == "\\" and position + 1 < len(line):
            position += 1
            fields[-1] += marks.get(line[position], line[position])
        else:
            fields[-1] += letter
        position += 1
    return fields


class Log:
    """Turns print() of the plugin into lines of the log."""

    def write(self, text):
        if text.strip():
            emit("log", "info", text.rstrip())

    def flush(self):
        pass


EVENTS = {"open": "files", "close": "files", "save": "files", "document": "files", "selection": "text", "unload": ""}
"""The events that a plugin can ask for, and the permission that each one needs."""


class Editor:
    """What a plugin has as "editor"."""

    def __init__(self):
        self._given, self._listeners, self._pressed = [], {}, None
        self._name, self._remote = "Plugin", None
        self.folder = ""
        self.commands, self.panels = {}, {}

    def command(self, id, title, run, detail=""):
        """Adds a command to the palette. `run` is a function without arguments."""
        self.commands[id] = run
        emit("command", id, title, detail)

    def panel(self, title, draw):
        """Adds a panel. `draw` takes the ui, and runs about once a second while the panel is open."""
        self.panels[title] = draw
        emit("panel", title)

    def on(self, event, run):
        """Calls `run` when something happens in the editor. The names are those of the mods.

        "open"        path, a file was opened in a tab
        "close"       path, its tab was closed
        "save"        path, a file was saved in the editor
        "document"    path of the file in front, or None
        "selection"   path, its cursor, selection or text changed
        "unload"      no arguments, the plugin is turned off or starts again

        All but "unload" need a permission in plugin.json: "text" for "selection", and "files" for the others.
        """
        if event not in EVENTS:
            raise ValueError(f"There is no event {event} for plugins. There are: {', '.join(EVENTS)}")
        if (needed := EVENTS[event]) and needed not in self._given:
            raise PermissionError(f'The event {event} needs "permissions": ["{needed}"] in plugin.json')
        self._listeners.setdefault(event, []).append(run)
        emit("on", event)

    def status(self, text, detail="", run=None):
        """Shows a text in the status bar, instead of the one of before. An empty one takes it away.

        `detail` is its tooltip, and `run` a function without arguments for a click."""
        self._pressed = run
        emit("status", text, detail, int(run is not None))

    def log(self, text):
        emit("log", "info", text)

    def warn(self, text):
        emit("log", "warning", text)

    def call(self, operation, **parameters):
        """Asks for any operation of the module nexteditor and returns its answer: editor.call("open", path="notes.txt")."""
        import nexteditor

        if not os.environ.get("NEXTEDITOR"):
            raise nexteditor.EditorError("This editor takes no calls")
        emit("calling")
        try:
            self._remote = self._remote or nexteditor.connect(client=self._name)
            return self._remote.call(operation, **parameters)
        finally:
            emit("called")


class Ui:
    """What a panel draws with. Each call adds a row."""

    def __init__(self, pressed, values):
        self._pressed, self._values, self._index = pressed, values, 0

    def text(self, text):
        self._index += 1
        emit("widget", "text", text)

    def value(self, label, value):
        self._index += 1
        emit("widget", "value", label, value)

    def button(self, label):
        """True when the person pressed it."""
        self._index += 1
        emit("widget", "button", label)
        return self._pressed == self._index

    def slider(self, label, value, minimum, maximum):
        """The value that the person chose, or the first one."""
        self._index += 1
        value = self._values.get(self._index, value)
        emit("widget", "slider", label, value, minimum, maximum)
        return value


def report(file, folder):
    """The person wants the last place of the plugin, not the one inside a module that it called."""
    def own(name):
        if folder and os.path.isabs(name) and os.path.normcase(name).startswith(os.path.normcase(os.path.abspath(folder)) + os.sep):
            return os.path.relpath(name, folder).replace(os.sep, "/")
        return name if name == file else None

    kind, error, trace = sys.exc_info()
    places = [(own(frame.filename), frame.lineno) for frame in traceback.extract_tb(trace)]
    if isinstance(error, SyntaxError):
        places.append((own(error.filename or ""), error.lineno))
    place, line = next((each for each in reversed(places) if each[0]), (file, 0))
    text = error.msg if isinstance(error, SyntaxError) else str(error)
    emit("error", place, line or 0, f"{kind.__name__}: {text}", "")


def main():
    editor, file, folder = Editor(), "", ""
    sys.stdout = Log()
    for line in sys.stdin:
        kind, *rest = split(line.rstrip("\r\n"))
        try:
            if kind == "plugin":
                file, source, folder, editor._name, given = rest
                editor._given = given.split()
                editor.folder = folder
                if folder:
                    sys.path.insert(0, os.path.abspath(folder))
                exec(compile(source, file, "exec"), {"editor": editor, "__name__": "plugin"})
                emit("ready")
            elif kind == "run":
                editor.commands[rest[0]]()
                emit("done")
            elif kind == "event":
                for listener in list(editor._listeners.get(rest[0], ())):
                    listener(rest[1] or None)
                emit("done")
            elif kind == "pressed":
                if editor._pressed:
                    editor._pressed()
                emit("done")
            elif kind == "unload":
                for listener in editor._listeners.get("unload", ()):
                    listener()
            elif kind == "draw":
                values = {int(rest[i]): float(rest[i + 1]) for i in range(2, len(rest), 2)}
                editor.panels[rest[0]](Ui(int(rest[1]), values))
                emit("drawn", rest[0])
        except Exception:
            report(file, folder)
        if kind == "unload":
            return


if __name__ == "__main__":
    main()
