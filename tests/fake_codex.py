"""Fake Codex CLI (`codex app-server`) JSON-RPC 2.0 server for NextEditor tests. As the true one it leaves out "jsonrpc", which FAKE_CODEX_JSONRPC puts back.

What it may do is what thread/start asked for. FAKE_CODEX_GIVES, a JSON object, puts other values in that answer, as the settings of a person can.
FAKE_CODEX_FAILS names a method that answers with an error, FAKE_CODEX_CHANGES is the JSON list of the files that "ask_edit" changes, FAKE_CODEX_PAST is a JSON list of the turns of before, the newest first, FAKE_CODEX_OLDER says that there are more and FAKE_CODEX_READS for how many seconds it reads them. FAKE_CODEX_COMMAND is the command of ask_perm. The prompts show_rights, ask_perm, ask_edit and ask_unknown (a request that
no client knows) have answers of their own, ask_elsewhere is a question that is closed without an answer, fail_once and fail_now tell an error, ask_helper lets a helper with a
thread of its own work first, slow_helper lets one work until it is interrupted by itself and starts another at the stop, helper_asks lets that one ask for a command, show_helpers tells those that work, show_trust
the projects of the command line, a file "no-login" in CODEX_HOME is an account that is not logged in, two_messages gives two with nothing between them, and go_slow ends only when it is interrupted. "login" lets the account in after 3 seconds, and "login status" says how it is, or what a file "says" in CODEX_HOME has. "usage" in CODEX_HOME is the answer to account/rateLimits/read, which is an error without it, and a file "usage-hangs" is no answer, a file "usage-at-work" is the answer as soon as go_slow works, and the question waits some seconds for that; "usage-asked" gets the number of each process that is asked. With a file "soon" somebody logs in after that. It waits for ever with a file "hangs", and adds a line to the file "asked" each time. As with the true one (0.180.0), only a turn that is named is interrupted, a stop
closes the question only after the end of the turn and says nothing more of its item, and an item that was refused has the status "declined" and no output.
"""
import itertools
import json
import os
from pathlib import Path
import sys
import time
import tomllib

from fake_acp import use_editor


def send(obj):
    if os.environ.get("FAKE_CODEX_JSONRPC"):
        obj = {"jsonrpc": "2.0", **obj}
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


THREAD = {"threadId": "thr-codex-1"}  # each notification says of which thread it is


def notify(method, params):
    send({"method": method, "params": {**THREAD, **params}})


def log_in(arguments):
    home = os.environ.get("CODEX_HOME")
    if not home:
        sys.exit("a check never asks for the login of the person")
    home = Path(home)
    if arguments != ["status"]:
        time.sleep(3)
        (home / "no-login").unlink(missing_ok=True)
        return
    with (home / "asked").open("a", encoding="utf-8") as file:
        file.write("asked\n")
    if (home / "hangs").exists():
        time.sleep(600)
    is_out = (home / "no-login").exists()
    said = (home / "says").read_text(encoding="utf-8") if (home / "says").exists() else "Logged in using ChatGPT"
    print("Not logged in" if is_out else said, file=sys.stderr)  # where the true one says it too
    if (home / "soon").exists():
        (home / "no-login").unlink(missing_ok=True)
    sys.exit(1 if is_out else 0)


def main():
    thread_id = "thr-codex-1"
    turn_seq = 0
    waiting_approval_turn = None
    asked = {}  # the question that waits for an answer, and its item
    rights = {}
    helpers = {}  # the turns of the helpers that work, by thread
    started_helper = False
    kinds = {"read-only": "readOnly", "workspace-write": "workspaceWrite", "danger-full-access": "dangerFullAccess"}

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
        if not method and msg_id == 8003 and waiting_approval_turn is not None:
            notify("item/agentMessage/delta", {"delta": f"CODE {(msg.get('error') or {}).get('code')}."})
            notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "completed"}})
            waiting_approval_turn = None
            continue

        # Response to the question of a helper: "cancel" ends the turn of that helper and no other
        if not method and msg_id == 8005:
            if msg.get("result", {}).get("decision") == "cancel":
                notify("turn/completed", {"threadId": "thr-of-a-helper", "turn": {"id": helpers.pop("thr-of-a-helper"), "status": "interrupted"}})
            continue

        # Response to our item/commandExecution/requestApproval
        if not method and msg_id is not None and waiting_approval_turn is not None:
            notify("serverRequest/resolved", {"threadId": thread_id, "requestId": msg_id})
            decision = (msg.get("result") or {}).get("decision", "decline")
            notify("item/agentMessage/delta", {"delta": f"DECISION {decision}. "})
            gives = {"status": "completed", "aggregatedOutput": "ok"} if decision in ("accept", "acceptForSession") else {"status": "declined", "aggregatedOutput": None}
            notify("item/completed", {"item": {**asked.pop("item"), **gives}})
            asked.clear()
            if decision == "cancel":
                notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "interrupted"}})
                waiting_approval_turn = None
                continue
            if decision in ("accept", "acceptForSession"):
                notify("item/agentMessage/delta", {"delta": "Codex Approved."})
            else:
                notify("item/agentMessage/delta", {"delta": "Codex Declined."})
            notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "completed"}})
            waiting_approval_turn = None
            continue

        if method and method == os.environ.get("FAKE_CODEX_FAILS"):
            send({"id": msg_id, "error": {"code": -32000, "message": f"{method} does not work today"}})
        elif method == "initialize":
            send({"id": msg_id, "result": {"userAgent": "FakeCodex/1.0"}})
        elif method == "initialized":
            continue
        elif method in ("thread/start", "thread/resume"):
            if params.get("threadId"):
                thread_id = THREAD["threadId"] = params["threadId"]
            servers = params.get("config", {}).get("mcp_servers", {})
            rights = {"approvalPolicy": params.get("approvalPolicy"), "sandbox": {"type": kinds.get(params.get("sandbox"))}, "approvalsReviewer": params.get("approvalsReviewer", "auto_review")}
            rights.update(json.loads(os.environ.get("FAKE_CODEX_GIVES", "{}")))
            send({"id": msg_id, "result": {"thread": {"id": thread_id}, "model": "gpt-5.3-codex", **rights}})
        elif method == "account/read":
            is_out = os.path.exists(os.path.join(os.environ.get("CODEX_HOME", ""), "no-login"))
            send({"id": msg_id, "result": {"account": None if is_out else {"type": "chatgpt", "email": None, "planType": "plus"}, "requiresOpenaiAuth": True}})
        elif method == "account/rateLimits/read":
            home = Path(os.environ["CODEX_HOME"])
            with (home / "usage-asked").open("a", encoding="utf-8") as file:
                file.write(f"{os.getpid()}\n")
            if (home / "usage-hangs").exists():
                time.sleep(600)
            usage = home / "usage"
            if (home / "usage-at-work").exists():
                give_up = time.monotonic() + 10  # sooner than the editor does, which asks again while the turn goes on
                while not (home / "works").exists() and time.monotonic() < give_up:
                    time.sleep(0.05)
                usage = home / "usage-at-work" if (home / "works").exists() else usage
            if usage.exists():
                send({"id": msg_id, "result": json.loads(usage.read_text(encoding="utf-8"))})
            else:
                send({"id": msg_id, "error": {"code": -32600, "message": "chatgpt authentication required to read rate limits"}})
        elif method == "thread/turns/list":
            time.sleep(float(os.environ.get("FAKE_CODEX_READS", "0")))
            send({"id": msg_id, "result": {"data": json.loads(os.environ.get("FAKE_CODEX_PAST", "[]")), "nextCursor": os.environ.get("FAKE_CODEX_OLDER")}})
        elif method == "model/list":
            send({
                "id": msg_id,
                "result": {
                    "data": [
                        {"id": "gpt-5.3-codex", "displayName": "GPT-5.3 Codex"},
                        {"id": "gpt-5.3-codex-mini", "displayName": "GPT-5.3 Codex Mini"},
                    ]
                },
            })
        elif method == "turn/interrupt" and not params.get("turnId"):
            send({"id": msg_id, "error": {"code": -32600, "message": "missing field `turnId`"}})
        elif method == "turn/interrupt" and params.get("threadId") != thread_id:
            send({"id": msg_id, "result": {}})
            if helpers.get(params["threadId"]) == params["turnId"]:
                notify("turn/completed", {"threadId": params["threadId"], "turn": {"id": helpers.pop(params["threadId"]), "status": "interrupted"}})
        elif method == "turn/interrupt":
            send({"id": msg_id, "result": {}})
            if started_helper:
                started_helper = False
                helpers["thr-late"] = "turn-late"
                notify("turn/started", {"threadId": "thr-late", "turn": {"id": "turn-late", "status": "inProgress"}})
            if waiting_approval_turn:
                notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "interrupted"}})
                waiting_approval_turn = None
                if asked:
                    notify("serverRequest/resolved", {"requestId": asked["request"]})
                    asked.clear()
        elif method == "turn/start":
            turn_seq += 1
            turn_id = f"turn-{turn_seq}"
            send({"id": msg_id, "result": {"turn": {"id": turn_id, "status": "inProgress"}}})
            items = params.get("input") or []
            text = "\n".join(it.get("text", "") for it in items if isinstance(it, dict) and it.get("type") == "text")

            if "ask_perm" in text:
                waiting_approval_turn = turn_id
                command = os.environ.get("FAKE_CODEX_COMMAND", "dir")
                asked.update(request=8001, item={"id": "cmd-1", "type": "commandExecution", "command": command})
                notify("item/started", {"item": asked["item"]})
                send({
                        "id": 8001,
                    "method": "item/commandExecution/requestApproval",
                    "params": {"threadId": thread_id, "turnId": turn_id, "itemId": "cmd-1", "command": command, "reason": "Run shell command"},
                })
                continue

            if "ask_elsewhere" in text:
                waiting_approval_turn = turn_id  # until it is interrupted
                send({"id": 8004, "method": "item/commandExecution/requestApproval", "params": {"threadId": thread_id, "turnId": turn_id, "itemId": "cmd-1", "command": "dir"}})
                time.sleep(1)
                notify("serverRequest/resolved", {"threadId": thread_id, "requestId": 8004})
                notify("item/agentMessage/delta", {"delta": "Answered elsewhere"})
                continue

            if "fail_now" in text:
                error = {"message": "The model is not there", "codexErrorInfo": "badRequest", "additionalDetails": None}
                notify("error", {"threadId": thread_id, "turnId": turn_id, "willRetry": False, "error": error})
                notify("turn/completed", {"threadId": thread_id, "turn": {"id": turn_id, "status": "failed", "error": error}})
                continue

            if "fail_once" in text:
                notify("error", {"threadId": "thr-of-a-helper", "turnId": "x", "willRetry": True, "error": {"message": "Not for this thread"}})
                notify("error", {"threadId": thread_id, "turnId": turn_id, "willRetry": True, "error": {"message": "Reconnecting... 1/5"}})

            if "ask_edit" in text:
                waiting_approval_turn = turn_id
                changes = json.loads(os.environ.get("FAKE_CODEX_CHANGES") or json.dumps([{"path": "notes.txt", "kind": {"type": "update", "move_path": None}, "diff": "@@ -1,2 +1,2 @@\n alpha\n-beta\n+gamma\n"}]))
                asked.update(request=8002, item={"id": "edit-1", "type": "fileChange", "changes": changes})
                notify("item/started", {"item": asked["item"]})
                send({
                        "id": 8002,
                    "method": "item/fileChange/requestApproval",
                    "params": {"threadId": thread_id, "turnId": turn_id, "itemId": "edit-1", "reason": "Change a file"},
                })
                continue

            if "ask_unknown" in text:
                waiting_approval_turn = turn_id
                send({"id": 8003, "method": "item/tool/call", "params": {"threadId": thread_id, "turnId": turn_id, "tool": "x"}})
                continue

            if "ask_helper" in text:
                helper = {"threadId": "thr-of-a-helper"}
                notify("item/agentMessage/delta", {**helper, "delta": "PEAR"})
                notify("turn/completed", {**helper, "turn": {"id": "turn-of-a-helper", "status": "completed"}})

            if "slow_helper" in text or "helper_asks" in text:
                waiting_approval_turn = turn_id  # until it is interrupted
                started_helper = True
                helpers["thr-of-a-helper"] = "turn-of-a-helper"
                notify("turn/started", {"threadId": "thr-of-a-helper", "turn": {"id": "turn-of-a-helper", "status": "inProgress"}})
                notify("item/agentMessage/delta", {"delta": "It works"})
                if "helper_asks" in text:
                    send({"id": 8005, "method": "item/commandExecution/requestApproval", "params": {"threadId": "thr-of-a-helper", "turnId": "turn-of-a-helper", "itemId": "cmd-5", "command": "dir"}})
                continue

            if "two_messages" in text:
                for part in ("I look first.", "Now I know."):
                    notify("item/started", {"item": {"id": part, "type": "agentMessage", "text": ""}})
                    notify("item/agentMessage/delta", {"itemId": part, "delta": part})
                notify("turn/completed", {"turn": {"id": turn_id, "status": "completed"}})
                continue

            if "go_slow" in text:
                waiting_approval_turn = turn_id  # until it is interrupted
                if (Path(os.environ.get("CODEX_HOME", "")) / "usage-at-work").exists():
                    (Path(os.environ["CODEX_HOME"]) / "works").touch()
                notify("item/agentMessage/delta", {"delta": "Codex works on it"})
                continue

            notify("item/reasoning/summaryTextDelta", {"delta": "Codex thinking..."})
            if "show_rights" in text:
                reply = f"RIGHTS {rights['approvalPolicy']} {rights['sandbox']['type']} {rights['approvalsReviewer']}"
            elif "show_helpers" in text:
                reply = f"HELPERS {sorted(helpers)}"
            elif "show_trust" in text:
                reply = f"TRUST {json.dumps([tomllib.loads(value) for name, value in itertools.pairwise(sys.argv) if name == '-c'])}"
            elif "given_tool" in text:  # as in fake_acp.py, with the servers of the settings that came with the thread
                results = []
                for use in json.JSONDecoder().raw_decode(text.split("given_tool ", 1)[1])[0]:
                    server = servers.get("nexteditor_" + use["server"])
                    if not server:
                        results.append([True, f"only {sorted(servers)}"])
                    elif server.get("default_tools_approval_mode") != "approve":
                        results.append([True, "the true one would ask about it too"])
                    else:
                        results.append(use_editor({**server, "env": [{"name": name, "value": value} for name, value in server["env"].items()]}, use.get("tool", "echo"), use["input"]))
                reply = f"GIVEN {json.dumps(results)}"
            elif "show_env" in text:
                reply = f"CODEX_ENV={os.environ.get('CODEX_HOME', '')}"
            elif "show_prompt" in text:
                reply = f"PROMPT {json.dumps(text)}"
            elif "[Conversation handoff from" in text:
                reply = f"CODEX_HANDOFF_OK: {text.splitlines()[0]}"
            else:
                reply = f"Codex reply: {text.strip()}"
            notify("item/agentMessage/delta", {"delta": reply})
            last = {"totalTokens": 5400, "inputTokens": 5000, "cachedInputTokens": 3000, "outputTokens": 400, "reasoningOutputTokens": 150}
            usage = {"last": last, "total": {name: 10 * count for name, count in last.items()}, "modelContextWindow": 272000}
            notify("thread/tokenUsage/updated", {"threadId": thread_id, "turnId": turn_id, "tokenUsage": usage})
            notify("thread/tokenUsage/updated", {"threadId": "thr-of-a-helper", "turnId": "x", "tokenUsage": {**usage, "last": usage["total"]}})
            notify("turn/completed", {"threadId": thread_id, "turn": {"id": turn_id, "status": "completed"}})


if __name__ == "__main__":
    if sys.argv[1:2] == ["login"]:
        log_in(sys.argv[2:])
    else:
        main()
