"""MCP server of NextEditor, over stdio, for agents such as Claude.

    python python/nexteditor_mcp.py [folder]

The editor starts it with --inside for its own agent: then it works only with that editor. An agent that goes on while the editor
starts again (docs/specs/nexthost.md, Keepers) gets the window that has its conversation then, and no other. With --looks, for the agents of other
makers, it gives and runs only what looks, and send_message: such an agent decides by itself which of its tools it asks about, also in its mode for plans.

The tools are the operations of the editor ('nexteditor --operations'), and a few that work without one: open an editor,
and run Python. While the host runs, the one process for all the windows, its tools are in the list too: they are those that
it gives to an agent. This is a program apart from the editor, so it goes on when the editor closes, breaks or is built again.
Nothing here needs more than Python itself.
"""
import atexit
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time

import nextbrowser
import nexteditor

FOLDER = Path(__file__).resolve().parent
NAME = "nexteditor.exe" if os.name == "nt" else "nexteditor"
PROGRAM = FOLDER.parent / NAME  # beside its files
if not PROGRAM.is_file():
    PROGRAM = FOLDER.parent / "zig-out/bin" / NAME  # built from the source


def settings_folder():
    """Where programs keep what they remember of the person, as the editor finds it. None when the computer does not say it."""
    if os.name == "nt":
        return Path(os.environ["APPDATA"]) if "APPDATA" in os.environ else None
    given = os.environ.get("XDG_CONFIG_HOME", "")
    return Path(given) if os.path.isabs(given) else Path.home() / ".config"


REPORTS = ((settings_folder() or PROGRAM.parent) / "NextEditor/reports", PROGRAM.parent / "reports-of-checks")
VERSIONS = ("2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05")
LONGEST_TEXT = 40000
STARTS_IN = 60  # seconds
OPENS_AGAIN_IN = 20  # seconds that a call waits for the window which takes the conversation after a restart
HOST_ANSWERS_IN = 5  # seconds, only for the list of its tools
METHOD_NOT_FOUND, NOT_JSON = -32601, -32700

# They need the window, so the editor does not count them as reading, but it lets every agent do them without a question.
ALSO_LOOK = {"open", "screenshot"}
# What an agent of another maker has besides what looks. The editor knows it by the name of the client and says itself who sends.
ALSO_FOR_OTHERS = {"send_message"}
AGENT_TOOLS = {"agent_start", "agent_status", "agent_message", "agent_stop"}
# Taken out, so that no script and no editor that is started from here can speak as this conversation.
CONVERSATION = os.environ.pop("NEXTEDITOR_CONVERSATION", "")
OTHER_AGENT = "Agent of another maker"

INSTRUCTIONS_TO_LOOK = """Shows NextEditor, the code editor that you run in: status, documents (what is open and not saved), files, code (the text as it is on the
screen) and screenshot. It changes no file: use your own tools for that. board shows the person what you do and what waits for them. windows lists the other
windows and all conversations, and send_message writes to one of them, also in this window: leave no messages in files of theirs.
Before you end a turn of work call work: a text alone does not end it.
Name a file as a Markdown link and a click opens it. A picture that your answer names so is shown in the chat: do not call open for it."""

INSTRUCTIONS = """Controls NextEditor, a code editor. Start with editor_open, unless the person has the editor open already.
Look before changing: status, documents (what is open and not saved), files and code (the text as it is on the screen). Change a file that is
open with change_code: each call is one step of undo that the person can take back, and it is not in the file until save. For loops and
calculations use python, where the module nexteditor does the same. To change the editor itself while it runs, write a mod in .nexteditor/mods/<name>.py of the folder,
as python/mods/example_mod.py beside the editor shows, and ask for mods to see if it works. What has no tool of its own is done as a person does, with window and
window_input, and screenshot shows the result. When the person asks for a push, push_all sends the project and all its submodules in the right order,
which git push alone does not. windows lists the other windows of the editor, and of UzEditor, the editor of a game engine, with their conversations,
and send_message says something to one of them, or to another conversation of this window.""" + nextbrowser.INSTRUCTIONS

OWN_TOOLS = [
    {"name": "editor_open",
     "description": "Connects to the editor that has this folder open, or starts one. A hidden editor works without a window, closes with this server and loses what was not saved: use it to try things without disturbing the person.",
     "inputSchema": {"type": "object", "properties": {"folder": {"type": "string", "description": "Whole path of the folder. Without it, the editor that is open"}, "hidden": {"type": "boolean"}}, "additionalProperties": False}},
    {"name": "python",
     "description": "Runs Python with the module nexteditor, in a process of its own that starts in the open folder. Returns what it prints. Begin with: import nexteditor; ed = nexteditor.connect(). "
                    "Then ed.files(search='.py')['files'], ed.read(path), ed.replace(path, old, new), ed.save(), and every other tool as a method with the same parameters.",
     "inputSchema": {"type": "object", "properties": {"code": {"type": "string"}, "seconds": {"type": "number", "description": "Longest time that it may run, 60 by default"}}, "required": ["code"], "additionalProperties": False}},
]


def shortened(text):
    return text if len(text) <= LONGEST_TEXT else f"{text[:LONGEST_TEXT]}\n... {len(text) - LONGEST_TEXT} more letters. Ask for less"


def is_for_others(operation):
    return operation["readOnly"] or operation["name"] in ALSO_LOOK | ALSO_FOR_OTHERS


def described(operation):
    """An operation as a tool of MCP."""
    return {"name": operation["name"], "description": operation["description"], "inputSchema": operation["inputSchema"], "annotations": {"readOnlyHint": operation["readOnly"]}}


def crash_of(process, since):
    """The report of an editor that is gone, None when there is none. Another editor may break at the same time."""
    reports = [file for folder in REPORTS for file in (folder / "crashes").glob(f"*_{process}/crash.txt")]
    return next((file for file in reports if file.stat().st_mtime >= since), None)


def what_happened(report):
    """In the words of the report, which tells an editor that broke from one that something ended."""
    lines = report.read_text("utf-8", "replace").splitlines()
    return next((line.removeprefix("What:").strip() for line in lines if line.startswith("What:")), "It broke")


def host_pipe():
    """Name of the pipe of the host. The editor says which one is its own; without an editor it is the one of the person."""
    if (known := os.environ.get("NEXTHOST")) is None:
        store = Path(os.environ["APPDATA"], "NextEditor") if "APPDATA" in os.environ else None
        known = hashlib.sha256(store.absolute().as_posix().lower().encode()).hexdigest()[:16] if store else "none"
    return "NextHost-" + known


class Host:
    """The host of the editor. Every call has a connection of its own, because an answer can take minutes."""

    def __init__(self, folder):
        self.pipe, self.folder = host_pipe(), folder
        self.tools = []

    def is_open(self):
        return self.pipe in nexteditor.channels()

    def call(self, method, parameters):
        request = {"method": method, "client": "Agent", "from": {"folder": str(self.folder or "")}, "parameters": parameters}
        try:
            with self.connected() as pipe:
                line = json.dumps(request, ensure_ascii=False).encode() + b"\n"
                while line:
                    line = line[pipe.write(line):]
                answer = bytearray()
                while not answer.endswith(b"\n"):
                    block = pipe.read(1 << 16)
                    if not block:
                        raise OSError
                    answer += block
        except OSError:
            raise nexteditor.EditorError(f"The host of the editor ended before it answered {method}. Look at what was done before you ask again") from None
        answer = json.loads(answer)
        if "error" in answer:
            raise nexteditor.EditorError(answer["error"])
        return answer["result"]

    def connected(self):
        for _ in range(100):
            if not self.is_open():
                break
            try:
                return nexteditor.open_channel(self.pipe)
            except OSError:
                time.sleep(0.02)  # its next place is not ready yet
        raise nexteditor.EditorError("The host of the editor is not running. It starts with a window of the editor, when the settings let it")

    def find_tools(self, taken):
        """What it gives to an agent, without the names that are taken. Nothing while there is no host."""
        found = []

        def ask():
            try:
                found.extend(self.call("describe", {}))
            except (nexteditor.EditorError, ValueError):
                pass  # it is ending
        if self.is_open():
            asking = threading.Thread(target=ask, daemon=True)
            asking.start()
            asking.join(HOST_ANSWERS_IN)
        self.tools = [each for each in found if each["name"] not in taken]
        return self.tools


class Server:
    def __init__(self, folder=None, inside=False, looks=False):
        self.folder = folder
        self.inside = inside
        self.looks = looks
        self.drops_instructions = False  # Kimi Code gives its model only the descriptions of the tools
        self.editor = None
        self.session = os.environ.get("NEXTEDITOR_SESSION") if inside else None
        self.waits = True
        self.hidden = None
        self.operations = []
        self.host = Host(folder)
        self.had_host = self.host.is_open()
        self.had_browser = nextbrowser.is_known()
        atexit.register(self.end_hidden)

    # ─── The editor ──────────────────────────────────────────────────────────

    def end_hidden(self):
        if self.hidden and self.hidden.poll() is None:
            self.hidden.kill()

    def find_operations(self):
        """What the editor that is built now can do. Without one, only the tools of this server work."""
        if not PROGRAM.is_file():
            return []
        try:
            found = json.loads(subprocess.run([str(PROGRAM), "--operations"], capture_output=True, stdin=subprocess.DEVNULL, encoding="utf-8", timeout=20).stdout)
            # Only for a conversation whose steps are checked, or whose maker has no agents that the editor sees: for the others they would cost tokens in each request.
            left_out = (set() if os.environ.get("NEXTEDITOR_STEPS") == "1" else {"hand_in"}) | (set() if CONVERSATION else AGENT_TOOLS)
            return [each for each in found if each["name"] not in left_out]
        except (ValueError, OSError, subprocess.TimeoutExpired):
            return []

    def take_operations(self):
        """Tells the agent when an editor that was built again has other tools."""
        found = self.find_operations()
        if found and found != self.operations:
            self.operations = found
            send({"method": "notifications/tools/list_changed"})

    def follow_host(self):
        """Tells the agent when the host came or went, or the browser was connected, with their tools."""
        has, browser = self.host.is_open(), nextbrowser.is_known()
        if (has, browser) != (self.had_host, self.had_browser):
            self.had_host, self.had_browser = has, browser
            send({"method": "notifications/tools/list_changed"})

    def connected(self):
        """The editor of the last call, or the one that is open now."""
        give_up = time.monotonic() + (OPENS_AGAIN_IN if self.session and self.waits else 0)
        while not self.editor:
            try:
                self.editor, self.waits = nexteditor.connect(self.folder, client=OTHER_AGENT if self.looks else "Agent"), True
                self.editor.conversation = CONVERSATION
            except nexteditor.EditorError as problem:
                if time.monotonic() < give_up:
                    time.sleep(0.2)
                    continue
                self.waits = False  # the person may open it in hours, so the next calls do not wait too
                raise nexteditor.EditorError(str(problem) if self.inside else f"{problem}. Use editor_open with the folder") from None
        return self.editor

    def disconnect(self):
        if self.editor:
            self.editor.disconnect()
        self.editor = None

    def call_editor(self, name, parameters):
        editor, before = self.connected(), time.time()
        try:
            return editor.call(name, **parameters)
        except nexteditor.EditorGone as problem:
            self.disconnect()
            if self.session and not problem.was_asked:  # it closed since the last call, and another window has the conversation or will
                return self.call_editor(name, parameters)
            then = "Look at what was done before you ask again" if self.inside else "Open it again with editor_open"
            for _ in range(20):  # another process writes the report
                if report := crash_of(editor.process, before - 1):
                    raise nexteditor.EditorError(f"{problem}. {what_happened(report)}. The report is in {report}. {then}") from None
                time.sleep(0.1)
            raise nexteditor.EditorError(f"{problem}. {then}") from None

    def editor_open(self, folder=None, hidden=False):
        self.take_operations()
        if folder and not nexteditor.is_same(self.folder, folder):
            self.disconnect()
        self.folder = self.host.folder = folder or self.folder
        try:
            return self.connected().status()
        except nexteditor.EditorError:
            self.disconnect()  # it may have closed since the last call
        try:
            return self.connected().status()
        except nexteditor.EditorError:
            if not self.folder:
                raise
        self.start(hidden)
        return self.editor.status()

    def start(self, hidden):
        if not PROGRAM.is_file():
            raise nexteditor.EditorError(f"The editor is not built. Run 'zig build' in {FOLDER.parent}")
        if not Path(self.folder).is_dir():
            raise nexteditor.EditorError(f"There is no folder at {self.folder}")
        self.end_hidden()
        options = ["--hidden", "--size", "1920x1080", "--scale", "1", "--github", "off"] if hidden else []
        environment = {name: value for name, value in os.environ.items() if name not in ("NEXTEDITOR", "NEXTEDITOR_SESSION", "NEXTEDITOR_STEPS")}
        # A window of the person goes on when this server ends, and a hidden editor closes with it.
        apart = {}
        if not hidden:
            apart = {"creationflags": subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP} if os.name == "nt" else {"start_new_session": True}
        process = subprocess.Popen([str(PROGRAM), str(Path(self.folder).resolve()), *options], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=environment, **apart)
        self.hidden = process if hidden else None
        give_up = time.monotonic() + STARTS_IN
        while time.monotonic() < give_up:
            if process.pid in nexteditor.processes():
                self.editor = nexteditor.connect(process=process.pid, client="Agent")
                return
            if not hidden and process.poll() == 0:  # a window of the person starts again apart from this program, as another process
                try:
                    self.editor = nexteditor.connect(folder=self.folder, client="Agent")
                    return
                except nexteditor.EditorError:
                    pass  # it is still opening
            elif process.poll() is not None:
                raise nexteditor.EditorError(f"The editor ended at the start with code {process.returncode}. 2 means that it did not understand how it was started, or that the folder cannot be opened")
            time.sleep(0.05)
        raise nexteditor.EditorError("The editor started, but does not take connections. Its settings may not let other programs control it")

    # ─── Python ──────────────────────────────────────────────────────────────

    def python(self, code, seconds=60):
        environment = {**os.environ, "PYTHONPATH": os.pathsep.join(filter(None, [str(FOLDER), os.environ.get("PYTHONPATH")]))}
        folder = None
        try:
            state = self.call_editor("status", {})
            environment["NEXTEDITOR"], folder = str(state["process"]), state["folder"] or None
        except nexteditor.EditorError:
            environment.pop("NEXTEDITOR", None)  # a script can also work on files
        try:
            done = subprocess.run([sys.executable, "-X", "utf8", "-"], input=code, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace", cwd=folder, env=environment, timeout=seconds)
        except subprocess.TimeoutExpired as late:
            said = late.stdout or ""
            raise nexteditor.EditorError(f"It was ended after {seconds:g} seconds. It had printed:\n" + (said if isinstance(said, str) else said.decode("utf-8", "replace"))) from None
        if done.returncode:
            raise nexteditor.EditorError(f"It ended with code {done.returncode}\n{done.stdout}")
        return done.stdout or "Done. It printed nothing"

    # ─── MCP ─────────────────────────────────────────────────────────────────

    def tools(self):
        self.operations = self.find_operations() or self.operations
        if self.looks:
            tools = [described(each) for each in self.operations if is_for_others(each)]
            if self.drops_instructions and tools:
                tools[0]["description"] = f"{INSTRUCTIONS_TO_LOOK}\n\n{tools[0]['description']}"
            return tools
        own = [{**tool, "annotations": {"readOnlyHint": False}} for tool in self.own_tools()]
        self.had_host, self.had_browser = self.host.is_open(), nextbrowser.is_known()
        others = self.operations + self.host.find_tools({each["name"] for each in own + self.operations})
        return own + [described(each) for each in others] + (nextbrowser.TOOLS if self.had_browser else [])

    def own_tools(self):
        return [tool for tool in OWN_TOOLS if tool["name"] != "editor_open"] if self.inside else OWN_TOOLS

    def use(self, name, parameters):
        """The content of the answer of a tool."""
        if self.looks:
            self.operations = self.operations or self.find_operations()
            if name not in {each["name"] for each in self.operations if is_for_others(each)}:
                raise nexteditor.EditorError(f"{name} is not for this agent: with the tools of the editor it only looks, fills the board and sends messages. Use your own tools, which ask the person")
            result = self.call_editor(name, parameters)
        elif name in {tool["name"] for tool in self.own_tools()}:
            result = getattr(self, name)(**parameters)
        elif name in nextbrowser.NAMES:
            result = nextbrowser.use(name, parameters, Path(self.folder or os.getcwd()).name)
        elif name in {tool["name"] for tool in self.host.tools}:
            if self.inside:
                self.host.folder = self.call_editor("status", {})["folder"]  # a server of a window is not told which folder it has
            result = self.host.call(name, parameters)
        else:
            result = self.call_editor(name, parameters)
        content = []
        if isinstance(result, dict) and "png" in result:
            content.append({"type": "image", "data": result.pop("png"), "mimeType": "image/png"})
        if isinstance(result, dict) and "jpeg" in result:
            content.append({"type": "image", "data": result.pop("jpeg"), "mimeType": "image/jpeg"})
        if name in nextbrowser.NAMES:
            result = result["text"]
        text = result if isinstance(result, str) else json.dumps(result, ensure_ascii=False, separators=(",", ":"))
        return content + [{"type": "text", "text": shortened(text)}]

    def answer(self, method, parameters):
        if method == "initialize":
            self.drops_instructions = str((parameters.get("clientInfo") or {}).get("name", "")).startswith("kimi")
            asked = parameters.get("protocolVersion")
            return {"protocolVersion": asked if asked in VERSIONS else VERSIONS[0], "capabilities": {"tools": {"listChanged": True}},
                    "serverInfo": {"name": "nexteditor", "title": "NextEditor", "version": "1.0.0"}, "instructions": INSTRUCTIONS_TO_LOOK if self.looks else INSTRUCTIONS}
        if method == "ping":
            return {}
        if method == "tools/list":
            return {"tools": self.tools()}
        if method == "tools/call":
            try:
                return {"content": self.use(parameters["name"], parameters.get("arguments") or {}), "isError": False}
            except (nexteditor.EditorError, TypeError, OSError) as problem:  # TypeError is a parameter that a tool of this server does not have
                return {"content": [{"type": "text", "text": shortened(str(problem))}], "isError": True}
        raise LookupError(method)


class HostServer(Server):
    """For the talk of the assistant (--host-only): only what the host gives to its role, and never an editor or the browser."""
    def tools(self):
        return [described(each) for each in self.host.find_tools(set())]

    def use(self, name, parameters):
        return [{"type": "text", "text": shortened(json.dumps(self.host.call(name, parameters), ensure_ascii=False, separators=(",", ":")))}]

    def answer(self, method, parameters):
        answer = super().answer(method, parameters)
        if method == "initialize":
            answer["instructions"] = "The projects that are open in the windows of NextEditor."
        return answer


def send(message):
    sys.stdout.write(json.dumps({"jsonrpc": "2.0", **message}, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def main():
    sys.stdin.reconfigure(encoding="utf-8")
    sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    names = [each for each in sys.argv[1:] if each not in ("--inside", "--looks", "--host-only")]
    server = HostServer() if "--host-only" in sys.argv else Server(names[0] if names else None, inside="--inside" in sys.argv, looks="--looks" in sys.argv)
    for line in sys.stdin:
        if not line.strip():
            continue
        try:
            message = json.loads(line)
        except ValueError:
            send({"id": None, "error": {"code": NOT_JSON, "message": "This is not JSON"}})
            continue
        if "id" not in message or "method" not in message:
            continue  # a notification, or an answer to something that was never asked
        try:
            send({"id": message["id"], "result": server.answer(message["method"], message.get("params") or {})})
            server.follow_host()
        except LookupError as problem:
            send({"id": message["id"], "error": {"code": METHOD_NOT_FOUND, "message": f"There is no method {problem}"}})


if __name__ == "__main__":
    main()
