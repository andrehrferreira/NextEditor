"""Fake generic Agent Client Protocol (ACP) CLI for NextEditor tests.

Speaks ACP v1 JSON-RPC 2.0 over stdio using `configOptions` (the schema used by OpenCode,
Gemini, Kimi, and other standard ACP agents).

FAKE_ACP_MODES, a JSON object, changes its modes: "now" is the one it starts in, "all" are their ids, "refuses" are those that it does not take,
"about" are their descriptions, "with_model" is the one that a change of the model brings, "old" tells them as `modes` with session/set_mode, without an option, "unlisted"
takes them and does not tell them, as Grok, and "grouped" puts the choices of each option in groups.
FAKE_ACP_EFFORT is the id of an option for the effort, and with "late " before it that comes only with another model. Any other id is refused, and show_effort says what was asked.
show_start says its arguments and the `_meta` of the session.
FAKE_ACP_FAILS names a method that answers with an error, whose code is FAKE_ACP_ERROR (without it the one of a login that is gone), FAKE_ACP_SESSION is the id of a new session, and FAKE_ACP_HISTORY an old answer that
session/load says again, after the seconds of FAKE_ACP_READS, with FAKE_ACP_ASKED as another message before it. The prompt work_slow ends only when it is cancelled. The prompts show_prompt, show_variables, show_mode, show_session, show_servers, go_<mode>, ask_perm, ask_ways, ask_always, ask_box, ask_two (two questions
at once), ask_late (a question after session/cancel) and ask_unknown (a request that no client knows) have answers of their own.
editor_tool uses a tool of the editor for real, through the server of the session.
ask_after asks as an agent of its own that outlives the turn, and says AFTER and the answer. run_tools and a list asks about each {"title", "rawInput"} at once, with a "kind" when it is there; with "ways" as ask_ways, and with "told" the question has only the id of the tool. In a mode
of Kimi that does not ask about usual commands (yolo, auto) it says RAN and the title. show_tools says the names of the tools of the editor.
So have ask_command, ask_change and ask_changes, questions with no rawInput as those of Kimi, and show_usage, which tells the tokens as Grok.
FAKE_ACP_TASKS makes it know the command /tasks, as Kimi: a list of its answers, one for each question, and the last one stays. Each is {"text"}, with "before" and "after",
updates of a turn that it began by itself, and "late" when the answer comes in the middle of the next prompt. show_tasks says how often /tasks was asked.
use_tools and a list of updates sends them, but not the result of a tool that goes on in its background, as Kimi 2.11: only its model hears that. A result comes when the task is
over, and one after {"ends": <why>}, which ends the turn, is dropped. The end "never" leaves it at work until it is cancelled, as work_slow. With FAKE_ACP_AT_ONCE the result that a task goes on is sent, which no true run was seen to do.
With `login`, `logout`, `models` or `provider list` it is the program in a terminal: FAKE_ACP_LOGIN is what it says, FAKE_ACP_LOGIN_ENDS its exit code, and it adds
[arguments, variables] as a line to the file `asked` in the folder of the account.
FAKE_ACP_BILLING is a file with what `_x.ai/billing` of Grok answers. Without that file there is no such method. Each question adds a line to the file with "-asked" after its name.
FAKE_ACP_TIME is the time in milliseconds that it tells with each line of the history, as Grok. Without it there is none, as with Kimi.
FAKE_ACP_PLAY is a file with what it does for a message of the person ("begins"), for each one of the editor that work is left ("goes_on", a list of them, the last one
stays), for an answer from the board ("answered") and after a turn that was cut ("again"). Each is a list of {"do": <tool>, "input"}, {"editor": <tool of the editor>, "input"}
and {"say": <text>}. Each message and each answer of the editor is a line in the file with "-seen" after its name.
As the protocol wants, a turn that is cancelled ends only when all its questions have an answer.
"""
import json
import os
import re
import subprocess
import sys
import time


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def notify_update(session_id, update):
    """With "method" it goes as that one, as Grok tells its subagents. No true run was seen, the names are from its manual and its program."""
    update = dict(update)
    meta = {"_meta": update.pop("_meta")} if "_meta" in update else {}
    send({"jsonrpc": "2.0", "method": update.pop("method", "session/update"), "params": {"sessionId": session_id, "update": update, **meta}})


def goes_on_behind(update):
    """The result that Kimi gives only to its model, because the task is not over."""
    said = json.dumps(update.get("content", ""))
    return update.get("status") == "completed" and ("status: running" in said or "moved to the background." in said) and not os.environ.get("FAKE_ACP_AT_ONCE")


def variables():
    return {name: os.environ.get(name, "") for name in ("KIMI_CODE_HOME", "GROK_HOME", "XAI_API_KEY", "OPENCODE_CONFIG_CONTENT")}


def in_terminal():
    seen = variables()
    with open(os.path.join(seen["KIMI_CODE_HOME"] or seen["GROK_HOME"], "asked"), "a", encoding="utf-8") as file:
        file.write(json.dumps([sys.argv[1:], seen]) + "\n")
    print(os.environ.get("FAKE_ACP_LOGIN", ""))
    sys.exit(int(os.environ.get("FAKE_ACP_LOGIN_ENDS", "0")))


def use_editor(server, name, arguments):
    """Uses a tool of the server that the editor gives in session/new. If it failed, and its text."""
    asked = [{"id": 1, "method": "initialize", "params": {"clientInfo": {"name": "kimi-code"}}}, {"id": 2, "method": "tools/call", "params": {"name": name, "arguments": arguments}}]
    lines = "".join(json.dumps({"jsonrpc": "2.0", **each}) + "\n" for each in asked)
    env = {**os.environ, **{each["name"]: each["value"] for each in server.get("env") or []}}
    done = subprocess.run([server["command"], *server["args"]], input=lines, capture_output=True, encoding="utf-8", env=env, timeout=60)
    answers = [json.loads(line) for line in done.stdout.splitlines()]
    result = next(each["result"] for each in answers if each.get("id") == 2)
    return result["isError"], result["content"][0]["text"]


def tools_of(server):
    """The names of the tools that this server offers."""
    env = {**os.environ, **{each["name"]: each["value"] for each in server.get("env") or []}}
    asked = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": {}}) + "\n"
    done = subprocess.run([server["command"], *server["args"]], input=asked, capture_output=True, encoding="utf-8", env=env, timeout=60)
    return [each["name"] for each in json.loads(done.stdout.splitlines()[0])["result"]["tools"]]


def play(session_id, prompt, servers):
    """Does what FAKE_ACP_PLAY has for this message. False when that has nothing for it."""
    path = os.environ.get("FAKE_ACP_PLAY")
    if not path:
        return False
    with open(path, encoding="utf-8") as file:
        plays = json.load(file)

    def seen(kind, text):
        with open(path + "-seen", "a", encoding="utf-8") as file:
            file.write(json.dumps([kind, text]) + "\n")

    seen("message", prompt)
    if "[From the editor NextEditor" in prompt:
        with open(path + "-seen", encoding="utf-8") as file:
            times = sum(json.loads(line)[0] == "message" and "[From the editor NextEditor" in json.loads(line)[1] for line in file)
        goes_on = plays.get("goes_on") or [[{"say": "DONE"}]]
        steps = goes_on[min(times, len(goes_on)) - 1]
    else:
        steps = plays.get("answered" if "answers on the board" in prompt else "again" if "Continue from where you left off" in prompt else "begins")
    for number, step in enumerate(steps or [{"say": "Nothing to do"}]):
        if "say" in step:
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": step["say"]}})
            continue
        call = {"toolCallId": f"play-{time.monotonic_ns()}-{number}", "title": f"mcp__nexteditor__{step['editor']}" if "editor" in step else step["do"], "kind": "other", "rawInput": step.get("input", {})}
        notify_update(session_id, {"sessionUpdate": "tool_call", **call})
        failed, said = use_editor(servers[0], step["editor"], call["rawInput"]) if "editor" in step else (False, "ok")
        if "editor" in step:
            seen("failed" if failed else "answer", said)
        notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": call["toolCallId"], "status": "failed" if failed else "completed", "content": [{"type": "text", "text": said}]})
    return True


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ("login", "logout", "models", "provider"):
        in_terminal()
    session_id = os.environ.get("FAKE_ACP_SESSION", "acp-ses-1")
    pending_prompt_id = None
    pending_text = ""
    open_questions = 0
    tasks = json.loads(os.environ.get("FAKE_ACP_TASKS", "[]"))
    tasks_asked = 0
    late_tasks = None
    is_late = is_cancelled = False
    servers = []
    meta = None
    modes = {"now": "build", "all": ["build", "plan"], "refuses": [], "with_model": "", "old": False, "unlisted": False, "grouped": False, "about": {}, **json.loads(os.environ.get("FAKE_ACP_MODES", "{}"))}
    about = {"build": "Default build mode", "plan": "Read-only planning mode", **modes["about"]}

    effort = os.environ.get("FAKE_ACP_EFFORT", "")
    efforts = []

    def effort_option():
        return [{"id": effort, "name": "Thinking", "category": "thought_level", "type": "select", "currentValue": "low", "options": [{"value": each, "name": each} for each in ("low", "high")]}] if effort and " " not in effort else []

    def in_groups(choices):
        return [{"group": f"group-{at}", "name": f"Group {at}", "options": [each]} for at, each in enumerate(choices)] if modes["grouped"] else choices

    def ask_way(rpc_id, call, options):
        send({"jsonrpc": "2.0", "id": rpc_id, "method": "session/request_permission", "params": {"sessionId": session_id, "toolCall": call, "options": options}})

    def tell_tasks(late):
        if not late:
            return
        rpc_id, told = late
        for update in told.get("before", []):
            notify_update(session_id, update)
        notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": told["text"]}})
        send({"jsonrpc": "2.0", "id": rpc_id, "result": {"stopReason": "end_turn"}})
        for update in told.get("after", []):
            notify_update(session_id, update)

    def mode_option():
        choices = [{"value": each, "name": each.capitalize(), "description": about.get(each, "")} for each in modes["all"]]
        return {"id": "mode", "name": "Session Mode", "category": "mode", "type": "select", "currentValue": modes["now"], "options": in_groups(choices)}

    for raw in sys.stdin:
        line = raw.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            continue

        method = msg.get("method", "")
        msg_id = msg.get("id")
        params = msg.get("params") or {}

        # Response to our request that no client knows
        if not method and msg_id == 9004 and pending_prompt_id is not None:
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": f"CODE {(msg.get('error') or {}).get('code')}."}})
            send({"jsonrpc": "2.0", "id": pending_prompt_id, "result": {"stopReason": "end_turn"}})
            pending_prompt_id = None
            continue

        # Of ask_after, whose turn is over
        if not method and msg_id == 9200:
            answer = (msg.get("result") or {}).get("outcome") or {}
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": f"AFTER {answer.get('optionId', 'cancelled')}. "}})
            continue

        # Response to our session/request_permission
        if not method and msg_id is not None and pending_prompt_id is not None:
            open_questions -= 1
            answer = (msg.get("result") or {}).get("outcome") or {}
            outcome = answer.get("outcome", "cancelled")
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": f"CHOICE {answer.get('optionId', outcome)}. "}})
            if open_questions > 0:
                continue
            if is_cancelled:
                send({"jsonrpc": "2.0", "id": pending_prompt_id, "result": {"stopReason": "cancelled"}})
                pending_prompt_id = None
                continue
            if outcome == "selected":
                notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": "acp-tc-1", "status": "completed", "content": [{"type": "text", "text": "ok"}]})
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "ACP Done."}})
            else:
                notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": "acp-tc-1", "status": "failed", "content": [{"type": "text", "text": "denied"}]})
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "ACP Refused."}})
            send({"jsonrpc": "2.0", "id": pending_prompt_id, "result": {"stopReason": "end_turn"}})
            pending_prompt_id = None
            continue

        if method and method == os.environ.get("FAKE_ACP_FAILS"):
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": int(os.environ.get("FAKE_ACP_ERROR", "-32000")), "message": f"{method} does not work today"}})
        elif method == "_x.ai/billing" and os.path.isfile(os.environ.get("FAKE_ACP_BILLING", "")):
            with open(os.environ["FAKE_ACP_BILLING"] + "-asked", "a", encoding="utf-8") as file:
                file.write(json.dumps(variables()) + "\n")
            with open(os.environ["FAKE_ACP_BILLING"], encoding="utf-8") as file:
                send({"jsonrpc": "2.0", "id": msg_id, "result": json.load(file)})
        elif method == "_x.ai/billing":
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32601, "message": "Method not found"}})
        elif method == "initialize":
            send({
                "jsonrpc": "2.0",
                "id": msg_id,
                "result": {
                    "protocolVersion": 1,
                    "agentCapabilities": {"loadSession": True},
                    "agentInfo": {"name": "FakeACP", "version": "1.0"},
                },
            })
        elif method in ("session/new", "session/load"):
            servers = params.get("mcpServers") or []
            meta = params.get("_meta")
            if params.get("sessionId"):
                session_id = params["sessionId"]
            if method == "session/load" and os.environ.get("FAKE_ACP_HISTORY"):
                told = {"_meta": {"agentTimestampMs": int(os.environ["FAKE_ACP_TIME"])}} if os.environ.get("FAKE_ACP_TIME") else {}
                notify_update(session_id, {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "old question"}, **told})
                notify_update(session_id, {"sessionUpdate": "tool_call", "toolCallId": "old-1", "title": "Read", "rawInput": {}, **told})
                notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": "old-1", "status": "completed", **told})
                if os.environ.get("FAKE_ACP_ASKED"):
                    notify_update(session_id, {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": os.environ["FAKE_ACP_ASKED"]}})
                time.sleep(float(os.environ.get("FAKE_ACP_READS", "0")))
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": os.environ["FAKE_ACP_HISTORY"]}, **told})
            send({
                "jsonrpc": "2.0",
                "id": msg_id,
                "result": {
                    **({"sessionId": session_id} if method == "session/new" else {}),  # the answer of session/load has none
                    "configOptions": [
                        {
                            "id": "model",
                            "name": "Model",
                            "category": "model",
                            "type": "select",
                            "currentValue": "acp/fast",
                            "options": in_groups([
                                {"value": "acp/fast", "name": "ACP Fast"},
                                {"value": "acp/pro", "name": "ACP Pro"},
                            ]),
                        },
                        *([] if modes["old"] or modes["unlisted"] else [mode_option()]),
                        *effort_option(),
                    ],
                    **({"modes": {"currentModeId": modes["now"], "availableModes": [{"id": each, "name": each.capitalize()} for each in modes["all"]]}} if modes["old"] else {}),
                },
            })
            notify_update(session_id, {
                "sessionUpdate": "available_commands_update",
                "availableCommands": [{"name": "review", "description": "Review changes"}, {"name": "always-approve", "description": "Never ask"}, *([{"name": "tasks", "description": "List background tasks"}] if tasks else [])],
            })
        elif method == "session/set_config_option" and params.get("configId") == "mode":
            if params.get("value") in modes["all"] and params["value"] not in modes["refuses"]:
                modes["now"] = params["value"]
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option(), *effort_option()]}})
            else:
                send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32602, "message": "Invalid value"}})
        elif method == "session/set_mode":
            if params.get("modeId") in modes["all"] and params["modeId"] not in modes["refuses"]:
                modes["now"] = params["modeId"]
                send({"jsonrpc": "2.0", "id": msg_id, "result": {}})
            else:
                send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32602, "message": "Invalid value"}})
        elif method == "session/set_config_option" and params.get("configId") == "model" and modes["with_model"]:
            modes["now"] = modes["with_model"]
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option(), *effort_option()]}})
        elif method == "session/set_config_option" and params.get("configId") != "model":
            efforts.append(f"{params.get('configId')}={params.get('value')}")
            if params.get("configId") == effort:
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option(), *effort_option()]}})
            else:
                send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32602, "message": "Unknown option"}})
        elif method == "session/set_config_option" and effort.startswith("late "):
            effort = effort.removeprefix("late ")
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option(), *effort_option()]}})
        elif method in ("session/set_config_option", "session/set_model"):
            send({"jsonrpc": "2.0", "id": msg_id, "result": {}})
        elif method == "session/cancel":
            is_cancelled = True
            if is_late:
                open_questions = 1
                ask_way(9002, {"toolCallId": "acp-tc-1", "title": "Late", "kind": "edit", "rawInput": {}}, [{"optionId": "way-0", "kind": "allow_once", "name": "Yes"}])
            elif pending_prompt_id is not None and open_questions == 0:
                send({"jsonrpc": "2.0", "id": pending_prompt_id, "result": {"stopReason": "cancelled"}})
                pending_prompt_id = None
        elif method == "session/prompt":
            open_questions = 0
            is_cancelled = False
            blocks = params.get("prompt") or []
            pending_text = "\n".join(b.get("text", "") for b in blocks if isinstance(b, dict) and b.get("type") == "text")
            if pending_text == "/tasks":
                tasks_asked += 1
                if tasks:
                    told = tasks.pop(0) if len(tasks) > 1 else tasks[0]
                    if told.get("late"):
                        late_tasks = (msg_id, told)
                    else:
                        tell_tasks((msg_id, told))
                    continue
            if play(session_id, pending_text, servers):
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn"}})
                continue
            if "work_slow" in pending_text:
                pending_prompt_id = msg_id
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "ACP works on it"}})
                continue
            if "go_" in pending_text:
                modes["now"] = pending_text.split("go_")[1].split()[0]
                notify_update(session_id, {"sessionUpdate": "config_option_update", "configOptions": [mode_option(), *effort_option()]})
            is_late = "ask_late" in pending_text
            if is_late:
                pending_prompt_id = msg_id
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "ACP works on it. "}})
                continue
            if "ask_c" in pending_text and "use_tools" not in pending_text:  # "task_completed" has it too
                pending_prompt_id = msg_id
                open_questions = 1
                changes = [{"type": "diff", "path": f"{name}.txt", "oldText": f"old {name}", "newText": f"new {name}"} for name in ("one", "two")]
                texts = [{"type": "content", "content": {"type": "text", "text": text}} for text in ("rm notes.txt", "Working directory\nC:/work", "Requesting approval to run it")]
                content = texts if "ask_command" in pending_text else [*(changes if "ask_changes" in pending_text else changes[:1]), *texts[1:]]
                ask_way(9001, {"toolCallId": "acp-tc-1", "title": "Bash" if "ask_command" in pending_text else "Edit", "content": content},
                        [{"optionId": "approve_once", "kind": "allow_once", "name": "Approve once"}, {"optionId": "approve_always", "kind": "allow_always", "name": "Approve for this session"}, {"optionId": "reject", "kind": "reject_once", "name": "Reject"}])
                continue
            if "run_tools" in pending_text:
                wanted = json.JSONDecoder().raw_decode(pending_text.split("run_tools ", 1)[1])[0]
                if modes["now"] in ("yolo", "auto"):
                    notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": "".join(f"RAN {each['title']}. " for each in wanted)}})
                    send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn"}})
                    continue
                pending_prompt_id = msg_id
                open_questions = len(wanted)
                for at, each in enumerate(wanted):
                    call = {"toolCallId": f"run-{at}", **{name: each[name] for name in ("title", "kind", "rawInput") if name in each}}
                    notify_update(session_id, {"sessionUpdate": "tool_call", **call})
                    kinds = ["allow_once", "allow_once", "reject_once"] if each.get("ways") else ["allow_once", "allow_always", "reject_once"]
                    ask_way(9100 + at, {"toolCallId": call["toolCallId"]} if each.get("told") else call, [{"optionId": f"{kind}-{way}", "kind": kind, "name": f"{kind} {way}"} for way, kind in enumerate(kinds)])
                continue
            if "ask_after" in pending_text:
                call = {"toolCallId": "after-1", "title": "Bash", "kind": "execute", "rawInput": {"command": "rm notes.txt"}}
                notify_update(session_id, {"sessionUpdate": "tool_call", **call})
                ask_way(9200, call, [{"optionId": kind, "kind": kind, "name": kind} for kind in ("allow_once", "reject_once")])
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn"}})
                continue
            if "ask_unknown" in pending_text:
                pending_prompt_id = msg_id
                send({"jsonrpc": "2.0", "id": 9004, "method": "fs/read_text_file", "params": {"sessionId": session_id, "path": "notes.txt"}})
                continue
            if any(each in pending_text for each in ("ask_ways", "ask_always", "ask_box", "ask_two")):
                pending_prompt_id = msg_id
                open_questions = 2 if "ask_two" in pending_text else 1
                is_box = "ask_box" in pending_text  # a tool with the name of a box of the editor
                call = {"toolCallId": "acp-tc-1", "title": "ExitPlanMode" if is_box else "Which way?", "kind": "edit", "rawInput": {"path": "notes.txt"}}
                ways = [("allow_once", "Fast"), ("allow_once", "Safe"), ("allow_once", "Safe")]
                if is_box or "ask_always" in pending_text:
                    ways = [("allow_once" if is_box else "allow_always", "Yes")]
                options = [{"optionId": f"way-{at}", "kind": kind, "name": name} for at, (kind, name) in enumerate([*ways, ("reject_once", "No")])]
                notify_update(session_id, {"sessionUpdate": "tool_call", **call})
                for at in range(open_questions):
                    ask_way(9002 + at, call, options)
                continue
            if "use_tools" in pending_text:  # after it a list of updates, each with the id of its tool
                why = "end_turn"
                for update in json.JSONDecoder().raw_decode(pending_text.split("use_tools ", 1)[1])[0]:
                    if "ends" in update:
                        why = update["ends"]
                        break
                    if not goes_on_behind(update):
                        notify_update(session_id, update)
                if why == "never":
                    pending_prompt_id = msg_id
                    continue
                tell_tasks(late_tasks)
                late_tasks = None
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": why}})
                continue
            if "editor_tool" in pending_text:  # after it "silent" when it does not tell the use, the name of a tool of the editor and its input
                silent, name, arguments = re.search(r"editor_tool (silent )?(\w+) (\{.*\})", pending_text).groups()
                call = {"toolCallId": f"editor-{msg_id}", "title": f"mcp__nexteditor__{name}", "kind": "other", "rawInput": json.loads(arguments)}
                if not silent:
                    notify_update(session_id, {"sessionUpdate": "tool_call", **call})
                failed, said = use_editor(servers[0], name, call["rawInput"])
                if not silent:
                    notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": f"editor-{msg_id}", "status": "failed" if failed else "completed", "content": [{"type": "text", "text": said}]})
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": f"TOOL {'failed' if failed else 'done'}: {said}"}})
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn"}})
                continue
            if "ask_perm" in pending_text:
                pending_prompt_id = msg_id
                open_questions = 1
                is_bare = "ask_perm_bare" in pending_text  # OpenCode 1.15.5 tells the command only with the tool, not with the question
                notify_update(session_id, {"sessionUpdate": "tool_call", "toolCallId": "acp-tc-1", "title": "Bash", "rawInput": {} if is_bare else {"command": "echo hi"}})
                if is_bare:
                    notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": "acp-tc-1", "title": "Bash", "status": "in_progress", "rawInput": {"command": "echo hi"}})
                send({
                    "jsonrpc": "2.0",
                    "id": 9001,
                    "method": "session/request_permission",
                    "params": {
                        "sessionId": session_id,
                        "toolCall": {"toolCallId": "acp-tc-1", "title": "Bash", "rawInput": {} if is_bare else {"command": "echo hi"}},
                        "options": [
                            {"optionId": "allow_once", "kind": "allow_once", "name": "Allow"},
                            {"optionId": "reject_once", "kind": "reject_once", "name": "Reject"},
                        ],
                    },
                })
                continue

            notify_update(session_id, {"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": "Thinking via ACP."}})
            tell_tasks(late_tasks)
            late_tasks = None
            if "show_mode" in pending_text:
                reply = f"MODE {modes['now']}"
            elif "show_session" in pending_text:
                reply = f"SESSION {params.get('sessionId')}"
            elif "show_servers" in pending_text:
                reply = f"SERVERS {json.dumps([[each['name'], *each['args'][1:]] for each in servers])}"
            elif "show_tools" in pending_text:
                reply = f"TOOLS {' '.join(tools_of(servers[0]))}"
            elif "show_variables" in pending_text:
                reply = f"VARIABLES {json.dumps(variables())}"
            elif "show_start" in pending_text:
                reply = f"START {json.dumps([sys.argv[1:], meta])}"
            elif "show_effort" in pending_text:
                reply = f"EFFORT {' '.join(efforts)}"
            elif "show_tasks" in pending_text:
                reply = f"TASKS {tasks_asked}"
            elif "show_env" in pending_text:
                reply = f"ENV={os.environ.get('OPENCODE_CONFIG_DIR', '')}"
            elif "show_prompt" in pending_text:
                reply = f"PROMPT {json.dumps(pending_text)}"
            elif "[Conversation handoff from" in pending_text:
                reply = f"HANDOFF_OK: {pending_text.splitlines()[0]}"
            else:
                reply = f"ACP reply: {pending_text.strip()}"
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": reply}})
            usage = {"_meta": {"usage": {"inputTokens": 30, "cachedReadTokens": 20, "outputTokens": 5}}} if "show_usage" in pending_text else {}
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn", **usage}})


if __name__ == "__main__":
    main()
