"""A mod: Python inside of the editor. Change something here and save, and the editor changes at once.

"Plugins" in the bar at the left shows it, turns it off and says what went wrong. All that a mod can do is in
docs/specs/mods.md, and in python/mods/editor beside the editor.
"""
import editor
from editor import ui

state = editor.state  # a dict that stays when the file is saved, until the editor closes
state.setdefault("clicks", 0)
known = {"revision": 0, "working": []}


def words():
    document = editor.document()
    return len((document.selection or document.text).split()) if document else 0


def working():
    if known["revision"] != editor.agents_revision:  # a number that grows with each change, and costs nothing to ask for
        known["revision"] = editor.agents_revision
        known["working"] = [agent for chat in editor.agents() for agent in chat["agents"] if agent["state"] == "working"]
    return known["working"]


def draw():
    ui.value("Words", words())
    ui.value("Clicks", state["clicks"])
    if ui.button("Click me"):
        state["clicks"] += 1
    for agent in working():
        ui.value(agent["name"], agent["doing"])
    state["bar"] = ui.checkbox("Line over the window", state.get("bar", True))


def draw_over_the_window():
    if state.get("bar", True):
        x, y, width, height = ui.area()
        ui.rect(x, y, width, 2, "blue")


def upper():
    document = editor.document()
    if document and document.selection:
        document.selection = document.selection.upper()


editor.panel("My mod", draw)
editor.on("frame", draw_over_the_window)
editor.command(f"{__name__}.upper", "My Mod: Selection to Upper Case", upper)
