"""The table of models: which model an agent begins with, by the kind of its work.

Claude Code runs this before it starts an agent, because the editor gives it as a hook of the kind PreToolUse, with
nexteditor_model.py <count|on> <file of the counts> <kind=model>...
With "count" it only writes down what the table would have chosen. With "on" it also answers with that model, and only when it is a
smaller one than the agent would get, because auto mode checks each changed call again. A call that names a model, a type that fixes one,
and everything in doubt stay as they are. The words of the task are looked at here and are not kept: a line of the counts has the
kind of work, the models and the id of the call. It asks no model, and when it fails the call goes on as it was.
"""
from datetime import UTC, datetime
import json
import os
from pathlib import Path
import re
import sys
import time

FAMILIES = ("haiku", "sonnet", "opus", "fable")  # by the price, the smallest first
FREE_TYPES = ("", "general-purpose", "claude", "Explore")  # of Claude Code itself, without a model of their own
KINDS = ("search", "docs", "mechanical", "tests")  # a task with two of them counts as the last
TAIL = 512 * 1024  # of a conversation, to find the model of its last answer
LONGEST_WAIT = 0.5  # seconds for the answer that has the call
FIRST = 600  # letters of the order that say what it is about


def words(text):
    return re.compile(rf"\b(?:{text})\b", re.IGNORECASE)


# In English and in Portuguese: what is written in another language keeps its model. One of these keeps it, whatever else the task is.
HARD = words(r"architect\w*|design\w*|secure\w*|security|vulnerab\w*|review\w*|audit\w*|risk\w*|debug\w*|diagn[oó]s\w*|investig\w*|root cause|races?|deadlocks?|crash\w*|leaks?|migra\w*|decid\w*|plan|why|"
             r"arquitet\w*|seguran\w*|revis\w*|riscos?|causa raiz|depura\w*|vazamentos?|planej\w*|plano|por que")
HARD_ORDER = words(r"architecture|security|vulnerab\w*|root cause|race conditions?|deadlocks?|passwords?|payments?|arquitetura|segurança|causa raiz|senhas?|pagamentos?")
BUILDS = words(r"implement\w*|build|develop\w*|refactor\w*|rewrite|redesign\w*|port|integrate\w*|integration|features?|optimi[sz]e|constru\w*|desenvolv\w*|refator\w*|reescrev\w*|integra\w*|funcionalidades?|otimiz\w*")
CHANGES = words(r"fix\w*|repair\w*|add|change|update|edit|write|create|remove|delete|replace|improve|make|"
                r"corrig\w*|consert\w*|adicion\w*|mudar|alterar|atualiz\w*|editar|escrever|criar|remover|apagar|trocar|melhorar|fazer")
PATTERNS = {
    "tests": words(r"tests?|testes?|test suite"),
    "docs": words(r"docs?|documentation|readme|changelog|release notes|typos?|documentação|documentar"),
    "mechanical": words(r"renam(?:e|ing)|reformat|sort (?:the )?(?:imports|includes)|bump (?:the )?versions?|renomear|reformatar"),
}
SEARCH = re.compile(r"\s*(?:find|search|locate|list|look up|read|summari[sz]e|research|collect|count|explore|map|"
                    r"buscar|procurar|encontrar|localizar|listar|ler|resumir|pesquisar|levantar|contar|explorar|mapear)\b", re.IGNORECASE)
NUMBER = re.compile(r"\s*r\d+[\w-]*\s*:")  # of the request in the journal of Rulebook, before the words
# An order to change something, in a task that is called a search.
ORDERED = re.compile(r"(?:^\s*|:\s*|\b(?:then|and|to|depois|e|para)\s+)(?:implement|fix|repair|edit|refactor|rewrite|rename|delete|"
                     r"implement[ae]r?|corrij[ae]|corrigir|consert[ae]r?|edit[ae]r?|refator[ae]r?|apague|apagar)\b", re.IGNORECASE)
FORBIDDEN = words(r"not|never|don't|without|não|nunca|sem")


def kind_of(type, description, order):
    """One of KINDS, or "rest" for what keeps its model."""
    description = NUMBER.sub("", description, count=1)
    if HARD.search(description) or HARD_ORDER.search(order[:FIRST]):
        return "rest"
    kinds = []
    for part in re.split(r"[,;+&]|\band\b|\bthen\b", description):
        if not part.strip():
            continue
        found = next((kind for kind, pattern in PATTERNS.items() if pattern.search(part)), None)
        if BUILDS.search(part):
            return "rest"
        if SEARCH.match(part) and not CHANGES.search(part):
            found = "search"
        if not found and (type != "Explore" or CHANGES.search(part)):
            return "rest"
        kinds.append(found or "search")
    kind = max(kinds, key=KINDS.index, default="search" if type == "Explore" else "rest")
    if kind == "search" and any(ORDERED.search(each) and not FORBIDDEN.search(each) for each in re.split(r"[.;\n]", order)):
        return "rest"
    return kind


def family_of(model):
    return next((family for family in FAMILIES if family in str(model or "").lower()), None)


def answers_of(file):
    """The last answers in the file of a conversation, the newest first."""
    with file.open("rb") as lines:
        lines.seek(max(0, lines.seek(0, os.SEEK_END) - TAIL))
        for line in reversed(lines.read().split(b"\n")):
            if b'"assistant"' not in line:
                continue
            try:
                message = json.loads(line).get("message")
            except ValueError:  # the first can be a part of a line
                continue
            if isinstance(message, dict) and message.get("role") == "assistant" and family_of(message.get("model")):
                yield family_of(message["model"]), line


def model_of(asked):
    """The model of the conversation, or of the agent, that starts this one: it is the one that the new agent would get."""
    file, call, until = Path(asked["transcript_path"]), str(asked.get("tool_use_id", "")).encode(), time.monotonic() + LONGEST_WAIT
    if asked.get("agent_id"):
        file = file.with_suffix("") / "subagents" / f"agent-{asked['agent_id']}.jsonl"
    while True:
        try:
            model, line = next(answers_of(file), (None, b""))
        except OSError:
            model, line = None, b""
        # Claude Code writes the answer with this call a moment later. The one before it can be of another model, or there is none.
        if call in line or time.monotonic() > until:
            return model
        time.sleep(0.02)


def is_free(type, folder):
    """Whether an agent of this type takes the model of who starts it. False also for a type that is not found, such as one of a plugin."""
    account = Path(os.environ.get("CLAUDE_CONFIG_DIR") or Path.home() / ".claude")
    for place in (*(each / ".claude" for each in (folder, *folder.parents)), account):
        for file in sorted((place / "agents").rglob("*.md")):
            head = re.match(r"---\s*\n(.*?)\n---", file.read_text(encoding="utf-8-sig", errors="replace"), re.DOTALL)
            fields = dict(re.findall(r"^(name|model):[ \t]*[\"']?([^\"'\r\n]*)", head[1], re.MULTILINE)) if head else {}
            if fields.get("name", "").strip() == type:
                return fields.get("model", "").strip() in ("", "inherit")
    return type in FREE_TYPES


def choose(asked, table):
    """What is counted of this call, with the model of the table in "to" when it is a smaller one."""
    task = asked["tool_input"]
    type = str(task.get("subagent_type") or "")
    counted = {"time": datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%SZ"), "call": asked.get("tool_use_id", "")}
    if task.get("model"):
        return counted | {"kind": "named"}
    if os.environ.get("CLAUDE_CODE_SUBAGENT_MODEL") or not is_free(type, Path(asked["cwd"])):
        return counted | {"kind": "fixed"}
    kind, now = kind_of(type, str(task.get("description") or ""), str(task.get("prompt") or "")), model_of(asked)
    counted |= {"kind": kind, "from": now or ""}
    to = table.get(kind)
    return counted | ({"to": to} if to in FAMILIES and now and FAMILIES.index(to) < FAMILIES.index(now) else {})


def main(position, file, *lines):
    asked = json.loads(sys.stdin.buffer.read())
    counted = choose(asked, dict(line.lower().split("=", 1) for line in lines))
    counted["changed"] = position == "on" and "to" in counted
    if counted["changed"]:
        answer = {"hookEventName": "PreToolUse", "updatedInput": asked["tool_input"] | {"model": counted["to"]}}
        print(json.dumps({"hookSpecificOutput": answer}), flush=True)
    with open(file, "a", encoding="utf-8") as counts:
        counts.write(json.dumps(counted) + "\n")


if __name__ == "__main__":
    try:
        main(*sys.argv[1:])
    except (OSError, ValueError, KeyError, TypeError, AttributeError):  # the agent starts as it was asked
        pass
