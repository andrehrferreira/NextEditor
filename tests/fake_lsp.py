"""A language server for the tests. The words "error" and "warning" in a file are its problems.

python fake_lsp.py LOG [mode ...]: what it gets goes to the file LOG, one JSON for each line. Modes:
  falls    says why at its errors and ends at once        silent   never answers
  noise    writes other text before its messages          deaf     reads nothing after it is ready
  child    starts a program that would live on            stays    ignores that it shall end
  old      knows no version of the texts                  none     hears no files
  first    finds problems only when a file opens
  slow     answers a completion only after the next one       rubbish  answers the questions of the editor with nonsense
It completes the words of WORDS, and says of `make` where it is from: line 1 of the file "made.h" beside, or what the text says after "from ".
A name is in the texts that it has and in the files "other.*" beside the asker. The new name "outside" would change a file that is not in the folder.
To format makes one space of two.
A file with the words "end now" ends it, with a reason. The methods test/... do what their name says.
"""
import json
import os
import pathlib
import re
import subprocess
import sys
import threading
import time
from urllib.parse import urlparse
from urllib.request import url2pathname

LOG, MODES = sys.argv[1], sys.argv[2:]
turn = threading.Lock()
late = set()
texts = {}
held = []
RUBBISH = iter([5, "text", [None, 5, {"label": 5}], {"items": {"a": 1}}, {"contents": {"value": 5}}, {"signatures": [5]}, [{"uri": 5}], {"uri": "file:///", "range": []}] * 20)


def note(what):
    with open(LOG, "a", encoding="utf-8") as file:
        file.write(json.dumps(what) + "\n")


def raw(data):
    with turn:
        sys.stdout.buffer.write(data)
        sys.stdout.buffer.flush()


def framed(message):
    data = json.dumps({"jsonrpc": "2.0", **message}, ensure_ascii=False).encode()
    return b"Content-Length: %d\r\n\r\n" % len(data) + data


def send(**message):
    raw((b"a line that is no message\n" if "noise" in MODES else b"") + framed(message))


def receive():
    size = 0
    while (line := sys.stdin.buffer.readline()) not in (b"\r\n", b""):
        name, _, value = line.decode().partition(":")
        if name.lower() == "content-length":
            size = int(value)
    return json.loads(sys.stdin.buffer.read(size)) if size else None


def units(text):
    return len(text.encode("utf-16-le")) // 2


def check(document, text):
    if "end now" in text:
        print("the file ended it", file=sys.stderr, flush=True)
        os._exit(3)
    found = []
    for number, line in enumerate(text.split("\n")):
        for word in re.finditer("error|warning", line):
            start, end = units(line[: word.start()]), units(line[: word.end()])
            found.append({"range": {"start": {"line": number, "character": start}, "end": {"line": number, "character": end}},
                          "severity": 1 if word[0] == "error" else 2, "source": "fake", "message": f"{word[0]} in {line.strip()}"})
    version = {} if "old" in MODES else {"version": document["version"]}
    send(method="textDocument/publishDiagnostics", params={"uri": document["uri"], **version, "diagnostics": found})


def edit(line, start, end, text):
    return {"range": {"start": {"line": line, "character": start}, "end": {"line": line, "character": end}}, "newText": text}


def places(uri, name):
    """Every place of the name: [address, line, start, end]."""
    folder = pathlib.Path(url2pathname(urlparse(uri).path)).parent
    known = {**{file.as_uri(): file.read_bytes().decode() for file in sorted(folder.glob("other.*"))}, **texts}
    return [[address, number, units(line[: word.start()]), units(line[: word.end()])] for address, text in known.items() for number, line in enumerate(text.split("\n"))
            for word in re.finditer(rf"\b{name}\b", line)]


def know(method, params):
    """The answer to a question of the editor about a place."""
    if method == "formatting":
        return [edit(number, word.start(), word.end(), " ") for number, line in enumerate(texts[params["textDocument"]["uri"]].split("\n")) for word in re.finditer("  +", line)]
    line, column = params["position"]["line"], params["position"]["character"]
    text = texts[params["textDocument"]["uri"]].split("\n")
    before = text[line].encode("utf-16-le")[: column * 2].decode("utf-16-le")
    word = re.search(r"\w*$", before)[0]

    def here(new):
        return edit(line, column - units(word), column, new)
    if method in ("references", "rename"):
        found = places(params["textDocument"]["uri"], word + re.match(r"\w*", text[line][len(before):])[0])
        if method == "references":
            return [{"uri": uri, "range": edit(number, start, end, "")["range"]} for uri, number, start, end in found]
        changes = {}
        for uri, number, start, end in found:
            changes.setdefault(uri, []).append(edit(number, start, end, params["newName"]))
        if params["newName"] == "outside":
            changes[pathlib.Path(__file__).as_uri()] = [edit(0, 0, 0, "x")]
        return {"documentChanges": [{"textDocument": {"uri": uri, "version": None}, "edits": edits} for uri, edits in changes.items()]}
    if method == "completion":
        if before.endswith("."):
            return [{"label": "member", "kind": 5}, {"label": "method()", "kind": 2, "insertText": "method"}]
        return {"isIncomplete": False, "items": [
            {"label": "make_second", "sortText": "2", "kind": 3, "detail": "int"},
            {"label": " make_first(int a)", "sortText": "1", "kind": 3, "filterText": "make_first", "textEdit": here("make_first")},
            {"label": "make_with_header", "sortText": "3", "textEdit": here("make_with_header"), "additionalTextEdits": [edit(0, 0, 0, "#include <made>\n")]},
            {"label": "make_hidden\u202e\x07", "sortText": "4"},
            {"label": "make_snippet", "insertTextFormat": 2, "insertText": "make($1)"}]}
    if method == "hover":
        return {"contents": {"kind": "markdown", "value": "```cpp\nint " + re.match(r"\w*", text[line][len(before):])[0] + "()\n```\nMakes it."}}
    if method == "signatureHelp":
        if "(" not in before or before.endswith(")"):
            return None
        return {"signatures": [{"label": "make(int é, int b)", "parameters": [{"label": [5, 10]}, {"label": "int b"}]}], "activeParameter": before.count(",")}
    uri = params["textDocument"]["uri"]
    place = re.search("from (.*)", "\n".join(text))
    target = place[1] if place else uri.rpartition("/")[0] + "/made.h"
    return [{"uri": target, "range": {"start": {"line": 1, "character": 6}, "end": {"line": 1, "character": 10}}}]


def answer(message):
    method, params = message["method"], message.get("params")
    if method == "initialize":
        if "silent" in MODES:
            return
        sync = 0 if "none" in MODES else {"openClose": True, "change": 1, "save": {"includeText": True}}
        send(id=message["id"], result={"capabilities": {"textDocumentSync": sync, "hoverProvider": True, "definitionProvider": True, "referencesProvider": True, "documentFormattingProvider": True, "renameProvider": {"prepareProvider": False}, "completionProvider": {"triggerCharacters": ["."]},
                                                       "signatureHelpProvider": {"triggerCharacters": ["(", ","]}}})
        if "deaf" in MODES:
            time.sleep(60)
    elif method == "textDocument/didOpen" or (method == "textDocument/didChange" and "first" not in MODES):
        document = params["textDocument"]
        texts[document["uri"]] = document["text"] if method.endswith("Open") else params["contentChanges"][0]["text"]
        check(document, texts[document["uri"]])
    elif method in ("textDocument/completion", "textDocument/hover", "textDocument/definition", "textDocument/signatureHelp", "textDocument/references", "textDocument/formatting", "textDocument/rename"):
        result = next(RUBBISH) if "rubbish" in MODES else know(method.partition("/")[2], params)
        if "slow" in MODES and method.endswith("completion"):
            held.append((message["id"], result))
            if len(held) > 1:
                for number, old in (held.pop(), held.pop()):  # the new one first
                    send(id=number, result=old)
        else:
            send(id=message["id"], result=result)
    elif method == "shutdown" and "stays" not in MODES:
        send(id=message["id"], result=None)
    elif method == "exit" and "stays" not in MODES:
        sys.exit(0)
    elif method == "test/echo":
        send(id=message["id"], result=params)
    elif method == "test/refuse":
        send(id=message["id"], error={"code": -32000, "message": "I refuse"})
    elif method == "test/late":
        late.add(message["id"])  # its answer comes when nobody wants it any more
    elif method == "$/cancelRequest" and params["id"] in late:
        send(id=params["id"], result="late")
    elif method == "test/ask":
        for number, name in enumerate(["workspace/configuration", "workspace/applyEdit", "client/registerCapability", "test/unknown"]):
            send(id=f"own-{number}", method=name, params={"items": [{}, {}]})
        send(id=message["id"], result=None)
    elif method == "test/say":
        send(method="window/showMessage", params={"type": params["type"], "message": params["text"]})
        send(id=message["id"], result=None)
    elif method == "test/others":
        send(method="textDocument/publishDiagnostics", params={"uri": "file:///C:/not/open.cpp", "diagnostics": []})
        for strange in ([], "text", {"method": 5}, {"method": "textDocument/publishDiagnostics", "params": {"uri": 5, "diagnostics": "x"}}, {"id": 999999, "result": 1}):
            data = json.dumps(strange).encode()
            raw(b"Content-Length: %d\r\n\r\n" % len(data) + data)
        raw(b"Content-Length: 5\r\n\r\n{\"a\":")
        send(id=message["id"], result="still here")
    elif method == "test/broken":
        raw(params["text"].encode())
    elif method == "test/flood":
        block = framed({"method": "$/progress", "params": {"token": 1}}) * 1000
        while True:
            raw(block)
    elif method == "test/fall":
        print("the first line", file=sys.stderr)
        print("the reason of the fall", file=sys.stderr, flush=True)
        os._exit(3)


def main():
    note({"process": os.getpid(), "folder": os.getcwd()})
    if "child" in MODES:
        child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"])
        note({"child": child.pid})
    if "falls" in MODES:
        print("no config found", file=sys.stderr, flush=True)
        sys.exit(1)
    while (message := receive()) is not None:
        note(message)
        if "method" in message:
            answer(message)
    if "stays" in MODES:
        time.sleep(60)


main()
