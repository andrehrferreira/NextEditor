"""What a summary of a conversation has to keep, from the journal of Rulebook.

Claude Code runs this before it sums a conversation up, because the editor gives it as a hook of the kind PreCompact, and takes what
it prints as a part of its order for the summary. A folder without a journal gets nothing, and then Claude Code does as always. It
asks no model, and its text is short, because it is read once with the whole conversation.
"""
import json
from pathlib import Path
import re
import sys

LONGEST = 2800  # letters of the list, far below the 10,000 that Claude Code takes
WORDS, STATE = 200, 160  # of a request, and of how far it is


def cut(text, longest):
    text = " ".join(str(text or "").split())
    return text if len(text) <= longest else text[: longest - 1].rstrip() + "…"


def journal_of(asked):
    """The list of the requests of this conversation, in the folder where it works or one above it."""
    session, folder = str(asked["session_id"]), Path(asked["cwd"])
    if not re.fullmatch(r"[\w-]+", session):
        return None
    files = (place / ".rulebook/sessions" / f"{session}.todo.json" for place in (folder, *folder.parents))
    return next((file for file in files if file.is_file()), None)


def order(asked):
    file = None if asked.get("agent_id") else journal_of(asked)  # an agent has another work than its conversation
    requests = json.loads(file.read_text(encoding="utf-8")).get("open") if file else None
    if not requests:
        return ""
    lines, left = [], LONGEST
    for request in sorted(requests, key=lambda request: not request.get("typed")):  # first what the person typed
        state = cut(request.get("now"), STATE)
        line = f"- {request['id']}: {cut(request.get('text'), WORDS)}" + (f" | Now: {state}" if state else "")
        if len(line) > left:
            break
        lines.append(line)
        left -= len(line)
    if len(lines) < len(requests):
        lines.append(f"- and {len(requests) - len(lines)} more in {file.as_posix()}")
    return "\n".join([
        "These requests are open in the journal of this conversation. For each one, keep what the person asked in their own words, what they decided, the files that were changed and the next step. "
        "Of work that is done, one line is enough.", *lines])


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    try:
        print(order(json.loads(sys.stdin.buffer.read())))
    except (OSError, ValueError, KeyError, TypeError, AttributeError):  # the summary goes on without it
        pass
