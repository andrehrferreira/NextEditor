"""Stands for UzEditor, the editor of a game engine, in the checks of the messages: a window with one conversation.

It is run by a copy of Python with the name of that editor, because the name of the program tells who it is. Its parameter is
JSON: "prefix" of its pipe, "taken" (file for the messages that it gets), "isOld" (from before the messages) and "window" (what it
says about itself). Each line of its input is {"process", ...}: a message for the editor of that process. It prints the answer.
"""
import _winapi
import json
import msvcrt
import os
from pathlib import Path
import sys
import threading

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "python"))
import nexteditor  # it is found through the line above

MOST_IN_A_ROW = 6
PARAMETERS = {"folder", "project", "text", "session", "inARow"}
ALREADY_THERE = 535  # code of Windows for a program that connected before anybody waited for it
ALREADY_LEFT = 232  # and for one that did not stay until then
BOTH_WAYS, NO_OTHER_COMPUTER, PLACES, SIZE = 3, 8, 255, 1 << 16

told = json.loads(sys.argv[1])
in_a_row = 0


def answer(method, parameters):
    global in_a_row
    window = told["window"]
    if method == "status":
        return {"result": {key: window[key] for key in ("project", "folder", "hidden")}}
    if told["isOld"] or method not in ("conversations", "take_message"):
        return {"error": f"There is no operation {method}"}
    if method == "conversations":
        return {"error": "It takes no parameters"} if parameters else {"result": window}
    if set(parameters) != PARAMETERS:
        return {"error": f"The parameters are {', '.join(parameters)}"}
    if (count := min(in_a_row + 1, parameters["inARow"])) > MOST_IN_A_ROW:
        return {"error": "Too many without a word of the person"}
    in_a_row = count
    with open(told["taken"], "a", encoding="utf-8") as file:
        file.write(json.dumps(parameters) + "\n")
    return {"result": {"delivered": True, "conversation": "Fix the door", "session": "s-1", "state": "It began to work on the message", "inARow": count}}


def serve(pipe):
    with open(msvcrt.open_osfhandle(pipe, 0), "r+b", buffering=0) as other:
        line = b""
        while block := other.read(SIZE):
            line += block
            if line.endswith(b"\n"):
                request, line = json.loads(line), b""
                other.write(json.dumps(answer(request["method"], request["parameters"])).encode() + b"\n")


def listen(pipe):
    while True:
        try:
            _winapi.ConnectNamedPipe(pipe)
        except OSError as problem:
            if problem.winerror not in (ALREADY_THERE, ALREADY_LEFT):
                raise
        following = place()  # before the answer, or after a short request the pipe would not be there for a moment
        threading.Thread(target=serve, args=(pipe,), daemon=True).start()
        pipe = following


def place():
    return _winapi.CreateNamedPipe(f"{nexteditor.PIPES}\\{told['prefix']}{os.getpid()}", BOTH_WAYS, NO_OTHER_COMPUTER, PLACES, SIZE, SIZE, 0, 0)


threading.Thread(target=listen, args=(place(),), daemon=True).start()
print("ready", flush=True)
for order in sys.stdin:
    message = json.loads(order)
    editor = nexteditor.connect(process=message.pop("process"), client="Another window")
    try:
        said = editor.take_message(**message)
        in_a_row = said["inARow"]
    except nexteditor.EditorError as problem:
        said = {"error": str(problem)}
    editor.disconnect()
    print(json.dumps(said), flush=True)
