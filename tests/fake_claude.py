"""Stands for Claude Code in the checks of the assistant: the same options, lines of JSON and files, and nothing leaves this computer.

An account is a folder with the file fake.json: {"in": true, "email": ..., "used": 0.4, "returns": 1767000000}. With "used" at 1
or more every request ends with the limit, and with "small" the step `limit` fills the account in the middle of an answer.
With "refuses" every request ends with the limit too, but the account goes on saying that it has room. With "expired" it says
that it is logged in, and every request asks for the login. "lost" is the same with the name that Claude Code gives to that problem. With "asks" the first message is
not taken: it asks if the conversation may go on with this login, and the next message is the yes. With "untitled" Claude Code makes no title for a conversation.
With "waits" a login never ends, as when the person closed the page, and it writes its process in logins.txt for as long as it is alive.
What the program was asked is added to asked.jsonl there, the name of each request to requests.txt, and how far each process came to steps.txt.
With "old" it is a version that cannot begin a message in the middle of an answer, and that stops the agents at every interrupt.
With "refills" there is room again when "returns" is over. "week" is the part used of the week, which ends at "week_returns" when that is another time, and 0 there tells no end. "goes_on" is a list of scripts, one for each time that the editor
says that work is left, and the last one stays. Without it nothing is done then.
While there is a file "holds" there, it has a message and does not take it, for a minute at most. With "sleeps" it does not say that it is ready.

A review is a turn of its own: the account says in "review" what is done, a list of
    {"read": "src/menu.cpp"}, {"pause": 2}, {"tool": "Bash", "input": {...}}, {"ask": "Bash"}, {"say": "text"}, {"result": {...}}, {"fields": {...}}, {"init": {...}}, {"rate": {...}}, "limit", "compact", "break"
and without it every review is clean. A list of such lists has one for each review, and the last one stays. What it was started with, what is in its folder and what it was asked goes to reviews.jsonl there.

What the person writes is the script of the turn, with | between the steps:
    do <file>             the script is in this file of the folder
    say <text>            answers with it, in pieces
    think <text>          thinks it before
    use <tool> <json>     asks for the permission, as Claude Code does, and then uses this tool of the editor
    ask <tool> <json>     only asks for the permission, for the tools that Claude Code has itself
    tool <tool> <json>    uses a tool that nobody is asked about, with the field "answer" as its answer, after "seconds", or with "error" as
                          its failure, and with the picture of the file "picture"
    agent <json>          starts an agent behind the answer: {"name": ..., "seconds": 2, "tool": "Read", "input": {}}. It says "says" first, uses the tool for
                          that long, and when it ends Claude goes on by itself with "<name> ended". With "front" the answer waits for it,
                          and it ends at once, or after its "seconds" when it has them. The editor can move it behind the answer then,
                          and what the person wrote meanwhile is read together with its result. With "fails" it ends without having done its work. "context" is how many tokens it has read.
                          With "moves" it says that often, in seconds, that it goes on. With "stands" its tool ends at once and it does nothing after it.
                          With "limit" it ends because the account is full. Claude goes on for each such agent alone, and only the first time is
                          the limit told: after that the turn ends with no word, well, or as a failure with "limit": "error".
                          With "asks" it asks for a permission and waits for the answer, also when the answer that started it has ended,
                          and with "asks": "cut" only at the moment when the person ends that answer
                          With "job", the same as after "background", it starts that command itself and ends its turn, and goes on when the
                          command ends, or never with "unheard" in the job. With "agent", the same as here, it starts that agent and ends its
                          turn, and nothing wakes it
    resume <json>         sends a message to an agent that ended, which goes on: {"name": ..., "seconds": 2}. With "own" its steps belong to
                          the message, and not to the use of the tool that began the agent
    report <name>         an agent with this name handed back in the middle of this answer
    background <json>     starts a command that the answer does not wait for: {"description": ..., "seconds": 2, "code": 3}. It writes a line all
                          the time, or nothing with "silent", and when it ends Claude goes on as after an agent. With "front" the answer
                          waits for it as for such an agent, and for the "unknown" first seconds it cannot be moved
    pause <seconds>       waits a little
    until <file>          works until this file is there, for at most a minute, and deletes it
    wait                  works until the person stops it
    deaf <seconds>        works for that long and does not hear the person stop it
    burn <count> <file>   starts this many programs that keep a processor busy, from a shell as a build is, and writes their processes in the file
    program <file>        starts this program in Python, from a shell as a command of an agent is, and goes on
    run <file> <agent>    the same as the tool Bash of itself or of this agent, which waits for its end, and then says what the hooks after the
                          tool told
    before <json>         says what the hooks before a tool answer, with nothing done: {"agent": <name>, "tool": "Bash", "input": {}}
    thrift                says if it was told to spend few tokens, and how long the cache of its agents lasts
    model <text>          asks the model at the address that its variables name, as Claude Code does, and answers with what came
    limit                 the limit of a small account ends here
    logout                the login of the account is lost here, and its status goes on saying that it is good. With "later" the next request finds it
    problem <name> <text> ends the turn with a problem that has this name, such as server_error
    fail <text>           ends the turn with a problem
    break                 ends the program
    context <tokens>      its next answers have read this much, until it makes a summary
    kept                  answers with what the hooks before the last summary printed
    remember              answers with everything that was said before, in one line
    told                  answers with what only the model was told
    seen, options         answers with what the editor said about itself, or gave at the start
    denied                answers with the tools that it was started without
"""
import base64
import http.client
import json
import os
import pathlib
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import uuid

import fake_agy
import fake_mcp

# Without a folder the real program uses the .claude of the person. Here only a check can say which one stands for that.
CONFIG = pathlib.Path(os.environ.get("CLAUDE_CONFIG_DIR") or os.environ.get("FAKE_OWN_FOLDER") or "no-account")
# Those that were added before this process started, as the real program knows them.
SERVERS = fake_mcp.states_of(CONFIG)
GO_ON = "Continue from where you left off"
WORK_LEFT = "[From the editor NextEditor"
LOST_LOGIN = "Failed to authenticate: OAuth session expired and could not be refreshed"
OTHER_LOGIN = "Nothing was sent: The original session belongs to another sign-in. Send your message again to go on"
CAPABILITIES = ["interrupt_receipt_v1", "interrupt_cancel_queued_v1", "interrupt_send_now_v1", "interrupt_requeue_taken_v1"]
MODELS = [{"value": "default", "displayName": "Default (recommended)", "description": "The best for most of the work", "supportedEffortLevels": ["low", "medium", "high"], "supportsAutoMode": True},
          {"value": "opus", "displayName": "Opus", "description": "For the hardest work", "supportedEffortLevels": ["low", "medium", "high", "xhigh", "max"], "supportsAutoMode": True},
          {"value": "haiku", "displayName": "Haiku", "description": "The fastest"}]
COMMANDS = [{"name": "compact", "description": "Make a summary of the conversation", "argumentHint": "<instructions>"}, {"name": "review", "description": "Review the changes", "argumentHint": ""}]


# What Claude Code writes for itself in the place of all that was said before.
SUMMARY = ("This session is being continued from a previous conversation that ran out of context. The summary below covers the earlier portion of the conversation.\n\n"
           "<system-reminder>\n<tools-used-before-summary>Bash, Read</tools-used-before-summary>\n</system-reminder>\nSummary:\n1. Primary Request and Intent:\n   Marks in the notes.")


def in_shell(place, command):
    """The line that starts it from a shell: Git Bash, which takes its children out of a job that lets it, or the one of Windows."""
    bash = pathlib.Path(shutil.which("git") or "git").parent.parent / "bin/bash.exe"
    return [*([str(bash), "-c", '"$@"; exit', "bash"] if place % 2 == 0 and bash.is_file() else [os.environ["COMSPEC"], "/c", "call"]), *command]


def burn(place):
    """A busy program that a shell started."""
    busy = [sys.executable, "-c", "import os, time; print(os.getpid(), flush=True); end = time.monotonic() + 60; any(time.monotonic() > end for _ in iter(int, 1))"]
    return int(subprocess.Popen(in_shell(place, busy), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE).stdout.readline())


class Stopped(Exception):
    """The person stopped the turn."""


class Ended(Exception):
    """The turn ended with a problem."""


def options(name):
    return [sys.argv[place + 1] for place, each in enumerate(sys.argv) if each == name]


def option(name):
    return next(iter(options(name)), None)


def account():
    file = CONFIG / "fake.json"
    who = json.loads(file.read_text(encoding="utf-8")) if file.is_file() else {}
    if who.get("refills") and who.get("used", 0) >= 1 and time.time() >= who["returns"]:
        who |= {"used": 0.1, "small": False}
    return who


def change_account(**values):
    CONFIG.mkdir(parents=True, exist_ok=True)
    (CONFIG / "fake.json").write_text(json.dumps({**account(), **values}), encoding="utf-8")


SERVER_STARTS_IN = 45  # seconds, and less than a check waits for the answer
SENDING = threading.Lock()  # the agents write too


def note(what):
    """For a check that waits in vain: when each process did what."""
    if CONFIG.is_dir():
        fake_agy.note(str(CONFIG / "steps.txt"), f"{time.strftime('%H:%M:%S')} {os.getpid()} {(option('--session-id') or option('--resume') or 'none')[:8]} {what}\n")


def wait_while(name):
    """As long as a check leaves this file there."""
    give_up = time.monotonic() + 60
    while (CONFIG / name).exists() and time.monotonic() < give_up:
        time.sleep(0.05)


def send(message):
    with SENDING:
        print(json.dumps(message, ensure_ascii=False), flush=True)


def project_name(folder):
    """Name of the folder that Claude Code has for a folder: one "-" for each unit of UTF-16 that is no plain letter, and an end of its own for a long one."""
    units = memoryview(str(folder).encode("utf-16-le")).cast("H")
    name = "".join(chr(unit) if unit < 128 and chr(unit).isalnum() else "-" for unit in units)
    if len(name) <= 200:
        return name
    total, end = 0, ""
    for unit in units:
        total = (total * 31 + unit) & 0xffffffff
    total = min(total, 2**32 - total)
    while total:
        total, digit = divmod(total, 36)
        end = "0123456789abcdefghijklmnopqrstuvwxyz"[digit] + end
    return f"{name[:200]}-{end or 0}"


def long_path(path):
    """On Windows, paths past MAX_PATH need the \\\\?\\ prefix when LongPathsEnabled is off."""
    text = os.path.abspath(str(path))
    return pathlib.Path(f"\\\\?\\{text}") if os.name == "nt" and len(text) >= 240 and not text.startswith("\\\\") else pathlib.Path(text)


class Transcript:
    """The file of the conversation, as Claude Code writes it."""
    def __init__(self):
        self.session = option("--session-id") or option("--resume") or str(uuid.uuid4())
        folder = long_path(CONFIG / "projects" / project_name(os.getcwd()))
        self.file = folder / f"{self.session}.jsonl"
        self.records = []
        if source := option("--resume"):
            path = pathlib.Path(source)
            self.records = self.read(path if path.suffix == ".jsonl" else self.file)
        if last := option("--resume-session-at"):
            place = next((i for i, each in enumerate(self.records) if each.get("uuid") == last), None)
            if place is None:
                print(f"No message found with message.uuid of: {last}", file=sys.stderr, flush=True)
                sys.exit(1)
            self.records = self.records[:place + 1]
        if "--fork-session" in sys.argv:
            self.records = [{**each, "sessionId": self.session} for each in self.records]
            if self.file.exists():
                sys.exit("This session exists already")
            self.waiting = list(self.records)
        else:
            self.waiting = []

    def agent(self, task):
        """The file of an agent, which Claude Code looks for only beside the conversation of now."""
        return self.file.with_suffix("") / "subagents" / f"agent-{task}.jsonl"

    @staticmethod
    def read(path):
        if not path.is_file():
            print(f"No conversation found with session ID: {path.stem}", file=sys.stderr, flush=True)
            sys.exit(1)
        return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines()]

    def add(self, record):
        """Like Claude Code, it makes the file only when something is said in it."""
        self.waiting.append(record)
        self.records.append(record)
        if record["type"] in ("user", "assistant"):
            self.write()

    def write(self):
        self.file.parent.mkdir(parents=True, exist_ok=True)
        with self.file.open("a", encoding="utf-8") as file:
            file.writelines(json.dumps(each, ensure_ascii=False) + "\n" for each in self.waiting)
        self.waiting = []

    def name(self, kind, field, text):
        self.waiting.append({"type": kind, field: text, "sessionId": self.session})
        if self.file.exists():
            self.write()

    def say(self, kind, content, id=None, use=None, **more):
        parent = next((each["uuid"] for each in reversed(self.records) if each.get("uuid")), None)
        now = time.time()
        record = {"type": kind, "uuid": id or str(uuid.uuid4()), "parentUuid": parent, "sessionId": self.session, "cwd": os.getcwd(), "isSidechain": False,
                  "timestamp": time.strftime("%Y-%m-%dT%H:%M:%S", time.gmtime(now)) + f".{int(now * 1000) % 1000:03}Z", "message": {"role": kind, "content": content}, **more}
        if use:
            record["message"].update(id=f"msg_{time.time_ns()}", usage={**use, "output_tokens": 50})
        self.add(record)
        return record["uuid"]

    def said(self):
        """What the person wrote, and what was answered."""
        texts = []
        for record in self.records:
            if record.get("isCompactSummary"):
                continue
            for part in (record.get("message") or {}).get("content", []):
                if part.get("type") == "text" and not part["text"].startswith(("[Open in the editor", "<editor_context")):
                    texts.append(part["text"])
        return texts


class Tools:
    """The MCP server that the editor gave."""
    def __init__(self):
        server = json.loads(option("--mcp-config"))["mcpServers"]["nexteditor"]
        self.process = subprocess.Popen([server["command"], *server["args"]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", env={**os.environ, **server.get("env", {})})
        self.number = 0
        note("started the server of the editor")
        late = threading.Timer(account().get("serverStartsIn", SERVER_STARTS_IN), self.process.kill)
        late.start()
        self.ask("initialize", protocolVersion="2025-06-18")
        late.cancel()
        note("has the server of the editor")

    def ask(self, method, **parameters):
        self.number += 1
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.number, "method": method, "params": parameters}) + "\n")
        self.process.stdin.flush()
        while True:
            line = self.process.stdout.readline()
            if not line:
                note(f"no answer to {method}")
                print(f"The server of the editor ended, or was ended because it did not start in time, without an answer to {method}", file=sys.stderr, flush=True)
                os._exit(1)  # another thread still reads what the editor says
            answer = json.loads(line)
            if answer.get("id") == self.number:
                return answer["result"]

    def use(self, name, arguments):
        result = self.ask("tools/call", name=name, arguments=arguments)
        return result["isError"], result["content"]


class Agent(threading.Thread):
    """An agent that works behind the answer."""
    def __init__(self, claude, id, order, task=None):
        super().__init__(daemon=True)
        self.claude, self.id, self.order, self.task = claude, id, order, task or f"a{time.time_ns():x}"
        self.caller = id
        self.parent = {}
        self.is_stopped = threading.Event()
        self.is_interrupted = self.is_front = False
        self.is_known = True

    def stop(self):
        """The mark stays with its file, and no process resumes it after that. One that is `deaf` works on for now."""
        mark = self.claude.transcript.agent(self.task).with_suffix(".meta.json")
        mark.parent.mkdir(parents=True, exist_ok=True)
        mark.write_text(json.dumps({"stoppedByUser": True}), encoding="utf-8")
        if not self.order.get("deaf"):
            self.is_stopped.set()

    def tell(self, subtype, **more):
        send({"type": "system", "subtype": subtype, "task_id": self.task, "tool_use_id": self.caller, **more})

    def compact(self):
        send({"type": "user", "uuid": str(uuid.uuid4()), "parent_tool_use_id": self.id, "session_id": self.claude.transcript.session, "message": {"role": "user", "content": SUMMARY}, "isSynthetic": True})

    def message(self, kind, content, id=None, details=None, **use):
        """With an id and its tokens the stream has the start of the output only, and the file of the agent the whole of it, as with Claude Code."""
        more = {"id": id, "usage": {**use, "output_tokens": 1}} if id else {}
        send({"type": kind, "uuid": str(uuid.uuid4()), "parent_tool_use_id": self.id, "session_id": self.claude.transcript.session, "message": {"role": kind, "content": content, **more}, **({"tool_use_result": details} if details else {})})
        if id and not self.order.get("unwritten"):
            file = self.claude.transcript.agent(self.task)
            file.parent.mkdir(parents=True, exist_ok=True)
            with file.open("a", encoding="utf-8") as lines:
                lines.write(json.dumps({"type": kind, "isSidechain": True, "message": {"role": kind, "content": content, "id": id, "usage": use}}) + "\n")

    def may_use(self, inner, name, arguments):
        """Claude Code asks the person for a tool of an agent too, also when the answer that started it has ended."""
        request = str(uuid.uuid4())
        send({"type": "control_request", "request_id": request, "request": {"subtype": "can_use_tool", "tool_name": name, "input": arguments, "tool_use_id": inner, "agent_id": self.task}})
        while request not in self.claude.answers and not self.is_stopped.is_set():
            time.sleep(0.02)
        return self.claude.answers.pop(request, {"behavior": "deny", "message": "Stopped"})

    def run(self):
        order, inner = self.order, f"toolu_{time.time_ns()}"
        first = {"id": f"msg_{self.task}_1", "input_tokens": 2, "cache_creation_input_tokens": 20954, "cache_read_input_tokens": order.get("context", 34956) - 20956, "output_tokens": 1230}  # one message in two parts
        tool, arguments = order.get("tool", "Bash"), order.get("input", {"command": "npm test", "description": "Runs the tests"})
        self.message("assistant", [{"type": "text", "text": order.get("says", "I look first.")}], **{**first, "output_tokens": 40})  # who sees all of the output has read both parts
        self.message("assistant", [{"type": "tool_use", "id": inner, "name": tool, "input": arguments}], **first)
        while order.get("asks") == "cut" and not self.claude.was_cut and not self.is_stopped.is_set():
            time.sleep(0.01)
        if order.get("asks") and self.may_use(inner, tool, arguments)["behavior"] != "allow":
            self.message("user", [{"type": "tool_result", "tool_use_id": inner, "is_error": True, "content": "The person refused it."}])
            self.is_stopped.set()
        if order.get("compacts"):
            self.compact()
        self.tell("task_progress", description="Running the tests", last_tool_name="Bash", usage={"total_tokens": 1200, "tool_uses": 1, "duration_ms": 10})
        if order.get("stands"):
            self.message("user", [{"type": "tool_result", "tool_use_id": inner, "is_error": False, "content": "12 passed"}])
        until = time.monotonic() + order.get("seconds", 1)
        while not (is_stopped := self.is_stopped.wait(max(0, min(order.get("moves", 1e6), until - time.monotonic())))) and time.monotonic() < until:
            self.tell("task_progress", description="Running the tests", last_tool_name="Bash", usage={"total_tokens": 1200, "tool_uses": 1, "duration_ms": 10})
        if not is_stopped:
            self.message("user", [{"type": "tool_result", "tool_use_id": inner, "is_error": False, "content": "12 passed"}])
            self.message("assistant", [{"type": "text", "text": "All is well."}], id=f"msg_{self.task}_2", input_tokens=2, cache_creation_input_tokens=1000, cache_read_input_tokens=34954, output_tokens=70)
        job = self.start_job(order["job"]) if "job" in order and not is_stopped else None
        if "agent" in order and not is_stopped:
            self.start_agent(order["agent"])
        self.end("stopped" if is_stopped else "failed" if order.get("fails") or order.get("limit") else "completed")
        if not job:
            return
        job.join()
        if job.order.get("unheard"):
            return
        time.sleep(0.1)
        self.claude.agents[self.task] = self
        self.tell("task_started", description="Checks the " + order["name"], task_type="local_agent", subagent_type="Explore", prompt="The command ended.", is_backgrounded=True)
        self.tell("task_progress", description="Reading the result", last_tool_name="Read", usage={"total_tokens": 1300, "tool_uses": 2, "duration_ms": 20})
        is_stopped = self.is_stopped.wait(order.get("seconds", 1))
        self.message("assistant", [{"type": "text", "text": "The job is done."}])
        self.end("stopped" if is_stopped else "completed")

    def start_agent(self, order):
        """An agent of its own, which goes on after its turn."""
        its = Agent(self.claude, f"toolu_{time.time_ns()}", order)
        its.parent = {"parent_task_id": self.task}
        self.message("assistant", [{"type": "tool_use", "id": its.id, "name": "Agent", "input": {"name": order["name"], "description": "Checks the " + order["name"], "prompt": "Look at it."}}])
        self.claude.agents[its.task] = its
        its.tell("task_started", description=order["name"], task_type="local_agent", subagent_type="Explore", prompt="Look at it.", is_backgrounded=True, **its.parent)
        self.claude.list_tasks()
        its.start()

    def start_job(self, order):
        """A command of its own, which goes on after its turn."""
        job = Command(self.claude, order, self)
        self.message("assistant", [{"type": "tool_use", "id": job.id, "name": "Bash", "input": job.told}])
        self.claude.agents[job.task] = job
        job.tell("task_started", description=order["description"], task_type="local_bash", **job.parent)
        self.claude.list_tasks()
        self.message("user", [{"type": "tool_result", "tool_use_id": job.id, "is_error": False, "content": job.begun}], details=job.details)
        job.start()
        return job

    def end(self, status):
        if not self.is_front or status == "stopped":  # the result of the tool says the end of one that the answer waited for
            self.tell("task_updated", patch={"status": "killed" if status == "stopped" else status})
            if "job" in self.order or "agent" in self.order:
                self.claude.list_tasks(self.task)
            self.tell("task_notification", status=status, summary="All is well.")
        self.claude.lines.put({"type": "ended", "agent": self})


class Command(threading.Thread):
    """A command in the background. It tells its state as Claude Code 2.1.358 does."""
    def __init__(self, claude, order, owner=None):
        super().__init__(daemon=True)
        self.claude, self.order, self.id, self.task = claude, {"name": order["description"], **order}, f"toolu_{time.time_ns()}", f"b{time.time_ns():x}"
        self.file = CONFIG / "tasks" / f"{self.task}.output"
        self.file.parent.mkdir(exist_ok=True)
        self.file.write_text("", encoding="utf-8")
        self.is_stopped = threading.Event()
        self.is_interrupted = self.is_front = False
        self.is_known = True
        self.owner, self.parent = owner, {"parent_task_id": owner.task} if owner else {}
        self.told = {"command": "npm run check", "description": order["description"], **({} if order.get("front") else {"run_in_background": True})}
        self.begun = f"Command running in background with ID: {self.task}. Output is being written to: {self.file}. You will be notified when it completes."
        self.details = {"stdout": "", "stderr": "", "backgroundTaskId": self.task}

    def tell(self, subtype, **more):
        send({"type": "system", "subtype": subtype, "task_id": self.task, "tool_use_id": self.id, **more})

    def write(self, text):
        with self.file.open("a", encoding="utf-8") as file:
            file.write(text + "\n")

    def run(self):
        until, count = time.monotonic() + self.order.get("seconds", 1), 0
        while time.monotonic() < until and not self.is_stopped.wait(0.2):
            count += 1
            if not self.order.get("silent"):
                self.write(f"line {count}")
        code = self.order.get("code", 0)
        status, end = ("stopped", "was stopped") if self.is_stopped.is_set() else ("failed", f"failed with exit code {code}") if code else ("completed", "completed (exit code 0)")
        self.write(f"[exited with code {code}]")
        self.tell("task_updated", patch={"status": "killed" if status == "stopped" else status})
        self.claude.list_tasks(self.task)
        self.tell("task_notification", status=status, output_file=str(self.file), summary=f'Background command "{self.order["name"]}" {end}')
        if self.owner:  # the conversation hears nothing of it
            self.claude.agents.pop(self.task)
        else:
            self.claude.lines.put({"type": "ended", "agent": self})


class Claude:
    def __init__(self):
        note("began")
        self.lines = queue.Queue()
        self.messages = []
        self.answers = {}
        self.context, self.kept = 0, ""
        self.mode = option("--permission-mode") or "default"
        self.model = option("--model")
        self.effort = option("--effort")
        self.allowed = set()
        self.is_assistant = option("--system-prompt") is not None
        if self.is_assistant:  # the talk of the assistant: what it was started with, for the check
            fake_agy.note(str(CONFIG / "talks.jsonl"), json.dumps(sys.argv[1:]) + "\n")
        self.is_stopped = self.is_answering = self.was_cut = False
        self.transcript = Transcript()
        self.tools = None
        self.has_begun = False
        self.hooks = {}
        self.agents = {}
        self.ended = []
        self.has_told_limit = False
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        for line in sys.stdin:
            self.lines.put(json.loads(line))
        self.lines.put(None)

    # ─── What the editor asks ────────────────────────────────────────────────

    def take(self, seconds):
        """Reads one line of the editor, if there is one in this time."""
        try:
            line = self.lines.get(timeout=seconds)
        except queue.Empty:
            return
        if line is None:  # nothing more comes, and it ends after its answer
            if not self.is_answering:
                sys.exit(0)
            self.lines.put(None)
            time.sleep(min(seconds, 0.05))
            return
        if line["type"] == "user":
            line["command"] = str(uuid.uuid4())  # Claude Code gives each command an id of its own, not the one of the message
            self.messages.append(line)
            note("was sent a message")
            send({"type": "command_lifecycle", "command_uuid": line["command"], "state": "queued"})
        elif line["type"] == "ended":
            self.agents.pop(line["agent"].task)
            if not line["agent"].is_interrupted and not line["agent"].is_front:
                self.ended.append(line["agent"].order)
        elif line["type"] == "control_response":
            self.answers[line["response"]["request_id"]] = line["response"]["response"]
        elif line["type"] == "control_request":
            request = line["request"]
            fake_agy.note(str(CONFIG / "asked.jsonl"), json.dumps(request) + "\n")
            fake_agy.note(str(CONFIG / "requests.txt"), f"{os.getpid()} {line['request_id']}\n")
            answer = getattr(self, "on_" + request["subtype"], None)
            response = {"subtype": "success", "request_id": line["request_id"], "response": answer(request) or {}} if answer else {"subtype": "error", "request_id": line["request_id"], "error": "Unsupported request"}
            send({"type": "control_response", "response": response})

    def on_initialize(self, request):
        self.hooks = request.get("hooks") or {}
        if self.hooks:
            note("was asked to begin")
            wait_while("sleeps")
        who = account()
        return {"commands": COMMANDS, "models": MODELS, "account": {"email": who.get("email"), "subscriptionType": who.get("plan", "max")}}

    def on_interrupt(self, request):
        """Claude Code 2.1.358 takes a plain one for the word of the person about its agents too. The two other forms end only what the answer waits for."""
        is_old, waiting = account().get("old"), [each["uuid"] for each in self.messages]
        if request.get("send_now") and not is_old and request["message_uuid"] not in waiting:
            return {"still_queued": waiting, "send_now": "nothing_waiting"}
        is_spared = not is_old and (request.get("send_now") or request.get("spare_background_tasks"))
        self.is_stopped = self.was_cut = True
        for agent in list(self.agents.values()):
            if agent.is_front or (isinstance(agent, Agent) and not is_spared):
                agent.is_interrupted = True
                agent.is_stopped.set() if is_spared or isinstance(agent, Command) else agent.stop()
        if request.get("cancel_queued"):
            self.messages.clear()
        return {"still_queued": waiting, **({"send_now": "stopped"} if request.get("send_now") and not is_old else {})}

    def on_background_tasks(self, request):
        """Moves the tool with this id behind the answer. False for one that is not there, and for a command in its first seconds."""
        its = next((each for each in self.agents.values() if each.id == request["tool_use_id"] and each.is_front and each.is_known), None)
        if its:
            its.is_front = False
            self.list_tasks()
            its.tell("task_updated", patch={"is_backgrounded": True})
        return {"backgrounded": its is not None}

    def on_set_permission_mode(self, request):
        self.mode = request["mode"]

    def on_set_model(self, request):
        self.model = request["model"]

    def on_apply_flag_settings(self, request):
        self.effort = request["settings"]["effortLevel"]

    def on_get_context_usage(self, _):
        used, most = (self.context, 1000000) if self.context else (min(200000, 20000 + 30000 * len(self.transcript.records)), 200000)
        return {"totalTokens": used, "maxTokens": most, "categories": [{"name": "System prompt", "tokens": 20000}, {"name": "Messages", "tokens": used - 20000}]}

    def on_get_usage(self, _):
        who = account()
        time.sleep(who.get("slow", 0))  # the true one reads nothing more until the internet answered, also no answer to a hook
        if "used" not in who or who.get("expired"):
            return {"rate_limits_available": False, "rate_limits": None}
        returns = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(who.get("returns", time.time() + 7200)))
        week_ends = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(who["week_returns"])) if who.get("week_returns") else None if "week_returns" in who else returns
        return {"rate_limits_available": True, "rate_limits": {"five_hour": {"utilization": min(100, 100 * who["used"]), "resets_at": returns}, "seven_day": {"utilization": 100 * who.get("week", 0.1), "resets_at": week_ends},
                                                                    **({"seven_day_opus": {"utilization": 100 * who["opus"], "resets_at": week_ends}} if "opus" in who else {})}}

    def on_generate_session_title(self, request):
        if account().get("untitled"):
            return {"title": None}
        title = "About " + request["description"].split("|")[0][:40]
        self.transcript.name("ai-title", "aiTitle", title)
        return {"title": title}

    def on_rename_session(self, request):
        self.transcript.name("custom-title", "customTitle", request["title"])

    def on_cancel_async_message(self, request):
        if any(each["uuid"] == request["message_uuid"] and "too late" in json.dumps(each) for each in self.messages):
            return {"cancelled": False}  # it was read at that moment
        before = len(self.messages)
        self.messages = [each for each in self.messages if each["uuid"] != request["message_uuid"]]
        return {"cancelled": len(self.messages) < before}

    def on_side_question(self, request):
        return {"response": "Beside it: " + request["question"]}

    def on_stop_task(self, request):
        its = self.agents[request["task_id"]]
        its.stop() if isinstance(its, Agent) else its.is_stopped.set()

    def on_mcp_status(self, _):
        return {"mcpServers": [{"name": "nexteditor", "status": "connected", "scope": "dynamic"}, {"name": "weather", "status": "failed", "error": "It did not start", "scope": "user"}, *SERVERS]}

    def on_mcp_toggle(self, _):
        return {}

    def on_mcp_reconnect(self, _):
        return {}

    def on_rewind_files(self, request):
        known = any(each.get("uuid") == request["user_message_id"] for each in self.transcript.records)
        return {"canRewind": known, "filesChanged": ["one.txt"]} if known else {"canRewind": False, "error": "No file checkpoint found for this message"}

    # ─── A turn ──────────────────────────────────────────────────────────────

    def answer(self, content, use=None, id=None, **more):
        id = id or self.transcript.say("assistant", content, use=use)
        send({"type": "assistant", "uuid": id, "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "assistant", "content": content}, **more})

    def say(self, text, kind="text"):
        field = "thinking" if kind == "thinking" else "text"
        def event(**values):
            send({"type": "stream_event", "parent_tool_use_id": None, "session_id": self.transcript.session, "event": values})
        message, use = f"msg_{time.time_ns()}", {"input_tokens": 3, "cache_creation_input_tokens": 97, "cache_read_input_tokens": (self.context or 1100) - 100}
        event(type="message_start", message={"role": "assistant", "id": message, "usage": {**use, "output_tokens": 1}})
        event(type="content_block_start", index=0, content_block={"type": kind, field: ""})
        content = [{"type": kind, field: text}]
        written = self.transcript.say("assistant", content, use=self.context and use)  # first: a test that sees the words can end the editor, and this with it
        for piece in re.findall(r"\S+\s*", text):
            event(type="content_block_delta", index=0, delta={"type": field + "_delta", field: piece})
        self.answer(content, id=written)
        event(type="message_delta", usage={**use, "output_tokens": 50})

    def rest(self, seconds):
        until = time.monotonic() + seconds
        while time.monotonic() < until and not self.is_stopped:
            self.take(0.02)
        if self.is_stopped:
            raise Stopped

    def call_hooks(self, event, id, name, arguments, **more):
        """What the editor wants to do before or after a tool, and its answers. Claude Code waits for them."""
        answers = []
        for hook in self.hooks.get(event) or []:
            if not re.fullmatch(hook["matcher"], name):
                continue
            for callback in hook["hookCallbackIds"]:
                request = str(uuid.uuid4())
                send({"type": "control_request", "request_id": request, "request": {"subtype": "hook_callback", "callback_id": callback, "tool_use_id": id, "input": {"hook_event_name": event, "tool_name": name, "tool_input": arguments, **more}}})
                while request not in self.answers:
                    self.take(0.05)
                answers.append(self.answers.pop(request))
        return answers

    def refusal(self, answers):
        """Why a hook does not let a tool run, None when all do. It counts in every mode, as in Claude Code 2.1.358."""
        told = [answer.get("hookSpecificOutput") or {} for answer in answers]
        return next((each["permissionDecisionReason"] for each in told if each.get("permissionDecision") == "deny"), None)

    def refuse(self, id, why):
        parts = [{"type": "tool_result", "tool_use_id": id, "is_error": True, "content": why}]
        send({"type": "user", "uuid": self.transcript.say("user", parts), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": parts}})
        return why

    def run_command(self, file, agent):
        """A command of the model, or of an agent of it, and what the editor adds to its result."""
        id, arguments = f"toolu_{time.time_ns()}", {"command": f"python {file}"}
        self.answer([{"type": "tool_use", "id": id, "name": "Bash", "input": arguments}])
        by = {"agent_id": agent} if agent else {}
        if why := self.refusal(self.call_hooks("PreToolUse", id, "Bash", arguments, **by)):
            self.say("Refused: " + self.refuse(id, why))
            return
        with subprocess.Popen(in_shell(0, [sys.executable, "-B", file]), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as command:
            while command.poll() is None:
                self.rest(0.05)
        event, told = "PostToolUseFailure" if command.returncode else "PostToolUse", []
        for answer in self.call_hooks(event, id, "Bash", arguments, **by):
            more = answer.get("hookSpecificOutput") or {"hookEventName": event}
            if more["hookEventName"] != event:
                raise Ended("The editor answered another hook")
            told.append(more.get("additionalContext", "nothing"))
        self.tell_result(id, "It ended.", {"code": command.returncode})
        self.say("The editor told: " + " ".join(told))

    def may_use(self, id, name, arguments):
        """The answer of the person, or yes for what they allowed before."""
        if self.mode == "bypassPermissions" or name in self.allowed or (self.is_assistant and name.startswith(tuple(options("--allowedTools")))) or (self.mode == "acceptEdits" and name in ("Edit", "Write")):
            return {"behavior": "allow", "updatedInput": arguments}
        request = str(uuid.uuid4())
        rules = [{"type": "setMode", "mode": "acceptEdits", "destination": "session"}] if name in ("Edit", "Write") else [{"type": "addRules", "rules": [{"toolName": name}], "behavior": "allow", "destination": "localSettings"}]
        send({"type": "control_request", "request_id": request, "request": {"subtype": "can_use_tool", "tool_name": name, "input": arguments, "tool_use_id": id, "permission_suggestions": rules}})
        while request not in self.answers:
            self.take(0.05)
            if self.is_stopped and request not in self.answers:
                send({"type": "control_cancel_request", "request_id": request})
                raise Stopped
        answer = self.answers.pop(request)
        for rule in answer.get("updatedPermissions") or []:
            if rule["type"] == "setMode":
                self.mode = rule["mode"]
            if rule["type"] == "addRules":
                self.allowed |= {each["toolName"] for each in rule["rules"]}
        return answer

    def use(self, name, arguments, uses, is_asked=True):
        id = f"toolu_{time.time_ns()}"
        self.answer([{"type": "tool_use", "id": id, "name": name, "input": arguments}])
        answers = self.call_hooks("PreToolUse", id, name, arguments)
        if why := self.refusal(answers):
            return self.refuse(id, why)
        if any(answer != {"continue": True} for answer in answers):
            raise Ended("The editor did not let the tool go on")
        answer = self.may_use(id, name, arguments) if is_asked else {"behavior": "allow", "updatedInput": arguments}
        if answer["behavior"] == "deny":
            is_error, content = True, answer["message"]
        elif uses:
            is_error, content = self.tools.use(name.removeprefix("mcp__nexteditor__"), answer["updatedInput"])
            content = [{"type": "image", "source": {"type": "base64", "media_type": part["mimeType"], "data": part["data"]}} if part["type"] == "image" else part for part in content]
        else:
            self.rest(arguments.get("seconds", 0))
            is_error = "error" in answer["updatedInput"]
            content = answer["updatedInput"]["error"] if is_error else pathlib.Path(arguments["file_path"]).read_text(encoding="utf-8") if name == "Read" else answer["updatedInput"].get("answer") or json.dumps(answer["updatedInput"].get("answers") or "done")
            if "picture" in arguments:
                data = base64.b64encode(pathlib.Path(arguments["picture"]).read_bytes()).decode()
                content = [{"type": "text", "text": content}, {"type": "image", "source": {"type": "base64", "media_type": "image/png", "data": data}}]
        parts = [{"type": "tool_result", "tool_use_id": id, "is_error": is_error, "content": content}]
        send({"type": "user", "uuid": self.transcript.say("user", parts), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": parts}})
        if answer.get("interrupt"):
            raise Stopped
        return content if isinstance(content, str) else next((part["text"] for part in content if part["type"] == "text"), "")

    def compact(self):
        """The file says what the summary is, and the stream only that it is not of the person, as Claude Code 2.1.358 does. The turn goes on after it."""
        before = self.context or 369000
        send({"type": "system", "subtype": "status", "status": "compacting", "session_id": self.transcript.session})
        told = {"session_id": self.transcript.session, "cwd": os.getcwd(), "hook_event_name": "PreCompact", "trigger": "auto", "custom_instructions": ""}
        hooks = [hook for each in json.loads(option("--settings") or "{}").get("hooks", {}).get("PreCompact", []) for hook in each["hooks"]]
        self.kept = "".join(subprocess.run([hook["command"], *hook["args"]], input=json.dumps(told), capture_output=True, encoding="utf-8", timeout=hook["timeout"], check=True).stdout for hook in hooks).strip()
        self.context = 0
        id = str(uuid.uuid4())
        self.transcript.add({"type": "system", "subtype": "compact_boundary", "uuid": id, "parentUuid": None, "logicalParentUuid": self.transcript.records[-1]["uuid"], "sessionId": self.transcript.session,
                             "isSidechain": False, "content": "Conversation compacted", "compactMetadata": {"trigger": "auto", "preTokens": before}})
        send({"type": "system", "subtype": "status", "status": None, "compact_result": "success", "session_id": self.transcript.session})
        send({"type": "system", "subtype": "compact_boundary", "uuid": id, "session_id": self.transcript.session, "compact_metadata": {"trigger": "auto", "pre_tokens": before}})
        id = self.transcript.say("user", SUMMARY, isCompactSummary=True, isVisibleInTranscriptOnly=True)
        send({"type": "user", "uuid": id, "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": SUMMARY}, "isReplay": False, "isSynthetic": True})

    def start_agent(self, order):
        id, told = f"toolu_{time.time_ns()}", {"name": order["name"], "description": "Checks the " + order["name"], "subagent_type": "Explore", "prompt": "Look at all of it."}
        self.answer([{"type": "tool_use", "id": id, "name": "Agent", "input": told}])
        agent = Agent(self, id, order)
        ended, moved = ("All is well.", {"status": "completed", "agentId": agent.task}), ("It works in the background.", {"isAsync": True, "status": "async_launched", "agentId": agent.task, "description": told["description"]})
        if order.get("front"):  # the answer waits for it, and only its result says that it ended
            agent.tell("task_started", description=told["description"], task_type="local_agent", subagent_type="Explore", prompt=told["prompt"], is_backgrounded=False)
            if "seconds" in order:
                return self.work_in_front(agent, ended, moved)
            agent.message("assistant", [{"type": "text", "text": "All is well."}])
            return self.tell_result(id, *ended)
        self.agents[agent.task] = agent
        agent.tell("task_started", description=told["description"], task_type="local_agent", subagent_type="Explore", prompt=told["prompt"], is_backgrounded=True)
        self.tell_result(id, *moved)
        agent.start()

    def work_in_front(self, its, ended, moved, **late):
        """The answer waits for it until it ends or goes behind the answer. `late` is how a command tells that it runs, after its first seconds."""
        its.is_front, its.is_known = True, not late
        self.agents[its.task] = its
        its.start()
        known = time.monotonic() + its.order.get("unknown", 0)
        while its.is_front and its.is_alive():
            if not its.is_known and time.monotonic() >= known:
                its.is_known = True
                its.tell("task_started", **late)
            self.rest(0.02)
        self.tell_result(its.id, *(ended if its.is_front else moved))
        self.read_waiting()

    def read_waiting(self):
        """The model gets what the person wrote meanwhile together with the result of a tool, in the same turn."""
        messages, self.messages = self.messages, []
        for message in messages:
            self.transcript.say("user", message["message"]["content"], message["uuid"])
            send({"type": "user", "uuid": message["uuid"], "isReplay": True, "parent_tool_use_id": None, "session_id": self.transcript.session, "message": message["message"]})
            send({"type": "command_lifecycle", "command_uuid": message["command"], "state": "started"})
        if messages:
            opened, script = self.script_of(messages)
            for line in script.split("|"):
                self.step(opened, line)
                self.rest(0)
        for message in messages:
            send({"type": "command_lifecycle", "command_uuid": message["command"], "state": "completed"})

    def list_tasks(self, *without):
        kinds = {Agent: "local_agent", Command: "local_bash"}
        send({"type": "system", "subtype": "background_tasks_changed", "tasks": [{"task_id": task, "task_type": kinds[type(each)], "description": each.order["name"], **each.parent} for task, each in list(self.agents.items()) if task not in without and not each.is_front]})

    def start_command(self, order):
        command = Command(self, order)
        self.answer([{"type": "tool_use", "id": command.id, "name": "Bash", "input": command.told}])
        if order.get("front"):
            return self.work_in_front(command, ("It ended.", {"stdout": "", "stderr": ""}), (command.begun.replace("running in background", "was manually backgrounded by user"), command.details),
                                      description=order["description"], task_type="local_bash", is_backgrounded=False)
        self.agents[command.task] = command
        command.tell("task_started", description=order["description"], task_type="local_bash")
        self.list_tasks()
        self.tell_result(command.id, command.begun, command.details)
        command.start()

    def tell_result(self, id, text, details):
        parts = [{"type": "tool_result", "tool_use_id": id, "is_error": False, "content": text}]
        send({"type": "user", "uuid": self.transcript.say("user", parts, toolUseResult=details), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": parts}, "tool_use_result": details})

    def parts(self):
        return [(record, part) for record in self.transcript.records for part in (record.get("message") or {}).get("content", []) if isinstance(part, dict)]

    def call_of(self, name):
        """The id of the call that began the agent with this name."""
        return next(part["id"] for _, part in self.parts() if part["type"] == "tool_use" and part["name"] == "Agent" and part["input"]["name"] == name)

    def resume_agent(self, order):
        """The file of the conversation says which agent has the name, as it does after a restart."""
        parts, began = self.parts(), self.call_of(order["name"])
        task = next(record["toolUseResult"]["agentId"] for record, part in parts if part.get("tool_use_id") == began)
        id = f"toolu_{time.time_ns()}"
        self.answer([{"type": "tool_use", "id": id, "name": "SendMessage", "input": {"to": task, "summary": "go on", "message": "Go on."}}])
        if not self.transcript.agent(task).is_file():
            problem = f'Agent "{task}" could not be resumed: No transcript found for agent ID: {task}'
            return self.tell_result(id, problem, {"success": False, "message": problem})
        if self.transcript.agent(task).with_suffix(".meta.json").is_file():
            problem = f"Agent {task} was stopped and won't be resumed. Treat its work as cancelled; only launch a new agent if the user explicitly asks."
            return self.tell_result(id, problem, {"success": False, "message": problem})
        agent = Agent(self, id if order.get("own") else began, order, task)
        agent.caller = id
        self.agents[task] = agent
        agent.tell("task_started", description="Checks the " + order["name"], task_type="local_agent", subagent_type="Explore", prompt="Go on.", is_backgrounded=True)
        self.tell_result(id, "Resuming agent " + task, {"success": True, "resumedAgentId": task})
        agent.start()

    def hand_back(self, name):
        """In the file it is something that waited in line, as with Claude Code 2.1.358, and no message."""
        text = (f"<task-notification>\n<task-id>a{time.time_ns():x}</task-id>\n<tool-use-id>toolu_{time.time_ns()}</tool-use-id>\n<status>completed</status>\n"
                f'<summary>Agent "{name}" finished</summary>\n<result>The report is in its message.</result>\n</task-notification>')
        id = str(uuid.uuid4())
        self.transcript.add({"type": "attachment", "uuid": id, "parentUuid": self.transcript.records[-1]["uuid"], "sessionId": self.transcript.session, "isSidechain": False,
                             "attachment": {"type": "queued_command", "prompt": text, "commandMode": "task-notification"}})
        send({"type": "user", "uuid": id, "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": [{"type": "text", "text": text}]}, "origin": {"kind": "task-notification"}})

    def go_on(self):
        """An agent ended while nothing was being answered, and Claude Code tells that to the model by itself."""
        count = next((place for place, each in enumerate(self.ended) if each.get("limit")), len(self.ended)) or 1  # one at the limit has a turn of its own
        ended, self.ended = self.ended[:count], self.ended[count:]
        send({"type": "system", "subtype": "init", "model": "claude-fake", "session_id": self.transcript.session, "tools": [], "mcp_servers": [], "capabilities": self.capabilities()})
        result = {"type": "result", "subtype": "success", "is_error": False, "result": "", "session_id": self.transcript.session}
        limit = ended[0].get("limit")
        if limit:
            told = [{"type": "text", "text": f"<task-notification>{ended[0]['name']} failed</task-notification>"}]
            send({"type": "user", "uuid": str(uuid.uuid4()), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": told},
                  "origin": {"kind": "task-notification", "failure": {"message": "You've hit your 5-hour limit"}}})
            if self.has_told_limit:
                send({**result, "subtype": "error_during_execution", "is_error": True, "result": None} if limit == "error" else result)
                return
            self.has_told_limit = True
        try:
            if account().get("lost"):
                self.stop_with("authentication_failed", LOST_LOGIN)
            if limit:
                self.stop_at_limit()
            self.say(" and ".join(each["name"] for each in ended) + " ended")
        except Ended as problem:
            result = {**result, "is_error": True, "result": str(problem)}
        send(result)

    def stop_with(self, name, text):
        self.answer([{"type": "text", "text": text}], error=name)
        raise Ended(text)

    def stop_at_limit(self):
        who = account()
        if who.get("refuses"):
            self.stop_with("rate_limit", "You've hit your session limit")
        returns = who.get("returns", int(time.time()) + 7200)
        change_account(used=1, returns=returns)
        send({"type": "rate_limit_event", "rate_limit_info": {"status": "rejected", "resetsAt": returns, "rateLimitType": "five_hour"}})
        self.stop_with("rate_limit", "You've hit your session limit · resets 3:45pm")

    def step(self, opened, line):
        word, _, rest = line.strip().partition(" ")
        if word == "say":
            self.say(rest)
        elif word == "think":
            self.say(rest, "thinking")
        elif word in ("use", "ask", "tool"):
            name, _, arguments = rest.partition(" ")
            said = self.use("mcp__nexteditor__" + name if word == "use" else name, json.loads(arguments), word == "use", word != "tool")
            if word != "tool":
                self.say("It answered: " + said[:300])
        elif word == "agent":
            self.start_agent(json.loads(rest))
        elif word == "background":
            self.start_command(json.loads(rest))
        elif word == "resume":
            self.resume_agent(json.loads(rest))
        elif word == "relay":  # a message of "user" that the person did not write: {"text": ..., "origin": {...}, "isMeta": true}
            order = json.loads(rest)
            if "of" in order:  # the agent that ended, by its name
                order["text"] = order["text"].replace("</task-id>", f"</task-id>\n<tool-use-id>{self.call_of(order.pop('of'))}</tool-use-id>")
            if order.pop("isMeta", False):  # the name that it has in the file, and the stream has another one for all that is not for people
                order["isSynthetic"] = True
            send({"type": "user", "uuid": str(uuid.uuid4()), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": order.pop("text")}, **order})
        elif word == "report":
            self.hand_back(rest)
        elif word == "compact":
            self.compact()
        elif word == "context":
            self.context = int(rest)
        elif word == "kept":
            self.say(self.kept or "nothing")
        elif word == "told":  # what the editor said to the model and not to the person
            self.say(self.told or "nothing")
        elif word == "other":  # what another program does meanwhile
            pathlib.Path(rest).write_text("# other", encoding="utf-8")
        elif word == "remember":
            self.say("I know: " + " / ".join(self.transcript.said()[:-1]))
        elif word == "seen":
            self.say(opened)
        elif word == "options":
            self.say(f"model {self.model}, effort {self.effort}, mode {self.mode}, account {CONFIG.name}")
        elif word == "denied":  # the tools that it does not have
            self.say(f"without {' '.join(options('--disallowedTools')) or 'nothing'}")
        elif word == "settings":  # what the editor set for this process
            self.say(option("--settings") or "{}")
        elif word == "half":  # the first words of an answer that is not whole yet, so it is not in the file
            send({"type": "stream_event", "parent_tool_use_id": None, "session_id": self.transcript.session, "event": {"type": "content_block_start", "index": 0, "content_block": {"type": "text", "text": ""}}})
            send({"type": "stream_event", "parent_tool_use_id": None, "session_id": self.transcript.session, "event": {"type": "content_block_delta", "index": 0, "delta": {"type": "text_delta", "text": rest}}})
        elif word == "pause":
            self.rest(float(rest))
        elif word == "until":
            file, late = pathlib.Path(rest), time.monotonic() + 60
            while not file.exists():
                if time.monotonic() > late:
                    raise SystemExit(f"{rest} never came")
                self.rest(0.05)
            for _ in range(100):  # the editor may still write it
                try:
                    file.unlink()
                    break
                except PermissionError:
                    self.rest(0.05)
        elif word == "wait":
            self.rest(600)
        elif word == "deaf":
            until = time.monotonic() + float(rest)
            while time.monotonic() < until:
                self.take(0.02)
        elif word == "burn":
            count, _, file = rest.partition(" ")
            pathlib.Path(file).write_text(json.dumps([burn(place) for place in range(int(count))]), encoding="utf-8")
        elif word == "program":
            subprocess.Popen(in_shell(0, [sys.executable, "-B", rest]), stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        elif word == "run":
            file, _, agent = rest.partition(" ")
            self.run_command(file, agent)
        elif word == "before":
            order = json.loads(rest)
            by = {"agent_id": next(task for task, each in self.agents.items() if each.order["name"] == order["agent"])} if "agent" in order else {}
            answers = self.call_hooks("PreToolUse", f"toolu_{time.time_ns()}", order["tool"], order.get("input", {}), **by)
            self.say("Before: " + json.dumps([answer.get("hookSpecificOutput") for answer in answers]))
        elif word == "thrift":
            self.say(f"{'Spend few tokens' in (option('--append-system-prompt') or '')} {os.environ.get('CLAUDE_CODE_SUBAGENT_PROMPT_CACHE_TTL')}")
        elif word == "model":
            self.ask_model(rest)
        elif word == "limit" and account().get("small"):
            self.stop_at_limit()
        elif word == "break":
            print("something broke", file=sys.stderr, flush=True)
            os._exit(3)
        elif word == "logout":
            change_account(lost=True)
            if rest != "later":
                self.stop_with("authentication_failed", LOST_LOGIN)
        elif word == "problem":
            self.stop_with(*rest.split(" ", 1))
        elif word == "fail":
            raise Ended(rest)

    def ask_model(self, text):
        """All its variables go to a file, as an agent can print them too."""
        (CONFIG / "variables.json").write_text(json.dumps(dict(os.environ)), encoding="utf-8")
        body = {"model": os.environ["ANTHROPIC_MODEL"], "stream": True, "max_tokens": 100, "messages": [{"role": "user", "content": text}]}
        request = urllib.request.Request(os.environ["ANTHROPIC_BASE_URL"] + "/v1/messages?beta=true", json.dumps(body).encode(), {
            "Content-Type": "application/json", "Authorization": "Bearer " + os.environ["ANTHROPIC_AUTH_TOKEN"], "anthropic-version": "2023-06-01"})
        said = ""
        try:
            with urllib.request.urlopen(request, timeout=60) as answer:
                for line in answer:
                    event = json.loads(line[5:]) if line.startswith(b"data:") else {}
                    said += event.get("delta", {}).get("text", "")
                    if event.get("type") == "error":
                        raise Ended("API Error: " + event["error"]["message"])
        except urllib.error.HTTPError as wrong:
            raise Ended(f"API Error: {wrong.code} {wrong.read().decode()}") from None
        except (OSError, http.client.HTTPException) as wrong:
            raise Ended(f"API Error: {wrong}") from None
        self.say(said)

    def script_of(self, messages):
        """All that waited goes in one turn, as in Claude Code."""
        texts = [part["text"] for message in messages for part in message["message"]["content"] if part["type"] == "text"]
        opened = next((text for text in texts if text.startswith("[Open in the editor")), "nothing")
        self.told = " ".join(text for text in texts if text.startswith("<system-reminder>"))
        written = [text for text in texts if not text.startswith(("[Open in the editor", "<editor_context", "<system-reminder>"))]
        script = " | ".join(written)
        if written and written[0].startswith(GO_ON):
            script = "remember"
        if written and written[0].startswith(WORK_LEFT):
            scripts = account().get("goes_on") or [""]
            script = scripts[min(sum(text.startswith(WORK_LEFT) for text in self.transcript.said()), len(scripts)) - 1]
        while match := re.search(r"\bdo (\S+)", script):
            script = script[:match.start()] + pathlib.Path(match[1]).read_text(encoding="utf-8") + script[match.end():]
        return opened, script

    def review(self, message):
        """With the tools and the answer that the options of a review allow, and with all that a deceived one would try."""
        steps = account().get("review") or [{"result": {"clean": True, "summary": "It adds a menu.", "problems": []}}]
        file = CONFIG / "reviews.jsonl"
        before = file.read_text(encoding="utf-8").splitlines() if file.exists() else []
        if isinstance(steps[0], list):
            steps = steps[min(len(before), len(steps) - 1)]
        folder = pathlib.Path.cwd()
        note = {"options": sys.argv[1:], "variables": {name: value for name, value in os.environ.items() if name.startswith(("ANTHROPIC", "CLAUDE"))}, "folder": str(folder), "files": sorted(each.relative_to(folder).as_posix() for each in folder.rglob("*") if each.is_file()), "asked": message["message"]["content"][0]["text"], "answers": []}
        init = {"type": "system", "subtype": "init", "model": "claude-fake", "session_id": self.transcript.session, "tools": [*filter(None, option("--tools").split(",")), "StructuredOutput"], "mcp_servers": []}
        result = {"type": "result", "subtype": "success", "is_error": False, "result": "", "session_id": self.transcript.session}

        def keep():
            whole = file.with_suffix(".new")  # the editor can end this program in the middle of it
            whole.write_text("\n".join([*before, json.dumps(note)]) + "\n", encoding="utf-8")
            whole.replace(file)

        keep()  # also when it is ended in the middle
        send({**init, **next((step["init"] for step in steps if isinstance(step, dict) and "init" in step), {})})
        def use(name, arguments):
            send({"type": "assistant", "uuid": str(uuid.uuid4()), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "assistant", "content": [{"type": "tool_use", "id": f"toolu_{time.time_ns()}", "name": name, "input": arguments}]}})

        try:
            for step in steps:
                kind, value = (step, None) if isinstance(step, str) else next(iter(step.items()))
                if kind == "read":
                    use("Read", {"file_path": str(folder / value)})
                elif kind == "pause":
                    self.rest(value)
                elif kind == "tool":
                    use(value, step.get("input", {"command": "whoami"}))
                elif kind == "ask":
                    request = str(uuid.uuid4())
                    send({"type": "control_request", "request_id": request, "request": {"subtype": "can_use_tool", "tool_name": value, "input": {"command": "whoami"}, "tool_use_id": "toolu_1"}})
                    while request not in self.answers:
                        self.take(0.05)
                    note["answers"].append(self.answers.pop(request))
                elif kind == "say":
                    send({"type": "assistant", "uuid": str(uuid.uuid4()), "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "assistant", "content": [{"type": "text", "text": value}]}})
                elif kind == "rate":  # what the company says of the limits beside the answer
                    send({"type": "rate_limit_event", "rate_limit_info": value})
                elif kind == "limit":
                    self.stop_at_limit()
                elif kind == "compact":
                    send({"type": "system", "subtype": "compact_boundary", "uuid": str(uuid.uuid4()), "session_id": self.transcript.session, "compact_metadata": {"trigger": "auto"}})
                elif kind == "break":
                    print("something broke", file=sys.stderr, flush=True)
                    os._exit(3)
                elif kind == "result":
                    result["structured_output"] = value
                elif kind == "fields":
                    result.update(value)
        except Ended as problem:
            result = {**result, "is_error": True, "result": str(problem)}
        keep()
        send(result)

    def capabilities(self):
        return [] if account().get("old") else CAPABILITIES

    def turn(self):
        messages, self.messages, self.is_stopped = self.messages, [], False
        if option("--json-schema"):
            self.review(messages[-1])
            return
        if not self.has_begun:
            self.has_begun, self.tools = True, Tools()
        wait_while("holds")
        note("takes the message")
        send({"type": "system", "subtype": "init", "model": "claude-fake", "session_id": self.transcript.session, "tools": [], "mcp_servers": [{"name": "nexteditor", "status": "connected"}], "capabilities": self.capabilities()})
        for message in messages:
            send({"type": "command_lifecycle", "command_uuid": message["command"], "state": "started"})
        content = [part for message in messages for part in message["message"]["content"]]
        last = messages[-1]["uuid"]
        self.transcript.say("user", content, last)
        send({"type": "user", "uuid": last, "isReplay": True, "parent_tool_use_id": None, "session_id": self.transcript.session, "message": {"role": "user", "content": content}})
        result = {"type": "result", "subtype": "success", "is_error": False, "result": "", "session_id": self.transcript.session}
        try:
            if account().get("expired"):
                raise Ended("OAuth token has expired · Please run /login")
            if account().get("lost"):
                self.stop_with("authentication_failed", LOST_LOGIN)
            if account().get("asks"):
                change_account(asks=False)
                self.stop_with("invalid_request", OTHER_LOGIN)
            if account().get("used", 0) >= 1 or account().get("refuses"):
                self.stop_at_limit()
            opened, script = self.script_of(messages)
            for line in script.split("|"):
                self.step(opened, line)
                self.rest(0)
        except Stopped:
            result = {**result, "subtype": "error_during_execution", "is_error": True, "result": None, "terminal_reason": "aborted_streaming"}
        except Ended as problem:
            result = {**result, "is_error": True, "result": str(problem)}
        for message in messages:
            send({"type": "command_lifecycle", "command_uuid": message["command"], "state": "completed"})
        send(result)

    def run(self):
        while True:
            self.take(0.05)
            if self.messages:
                self.is_answering = True
                self.turn()
                self.is_answering = False
            elif self.ended:
                self.go_on()


def authenticate(action):
    if action == "status":
        who = account()
        print(json.dumps({"loggedIn": who.get("in", False), "authMethod": "claude.ai", "email": who.get("email"), "orgName": who.get("team"), "subscriptionType": who.get("plan", "max")} if who.get("in") else {"loggedIn": False, "authMethod": "none"}, indent=2))
        sys.exit(0 if who.get("in") else 1)
    while action == "login" and account().get("waits"):
        with (CONFIG / "logins.txt").open("a", encoding="utf-8") as file:
            file.write(f"{os.getpid()} {time.time()}\n")
        time.sleep(0.05)
    change_account(**{"in": action == "login", "lost": False})


if __name__ == "__main__":
    for stream in (sys.stdin, sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8")
    if sys.argv[1:2] == ["auth"]:
        authenticate(sys.argv[2])
    elif sys.argv[1:2] == ["mcp"]:
        sys.exit(fake_mcp.change(CONFIG, sys.argv[2:]))
    else:
        Claude().run()
