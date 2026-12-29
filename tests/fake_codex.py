"""Fake Codex CLI (`codex app-server`) JSON-RPC 2.0 server for NextEditor tests.

What it may do is what thread/start asked for. FAKE_CODEX_GIVES, a JSON object, puts other values in that answer, as the settings of a person can.
FAKE_CODEX_FAILS names a method that answers with an error. The prompts show_rights, ask_perm, ask_edit and ask_unknown (a request that
no client knows) have answers of their own, and go_slow ends only when it is interrupted. As with the true one, only a turn that is named is interrupted.
"""
import json
import os
import sys


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def notify(method, params):
    send({"jsonrpc": "2.0", "method": method, "params": params})


def main():
    thread_id = "thr-codex-1"
    turn_seq = 0
    waiting_approval_turn = None
    rights = {}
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

        # Response to our item/commandExecution/requestApproval
        if not method and msg_id is not None and waiting_approval_turn is not None:
            decision = (msg.get("result") or {}).get("decision", "decline")
            notify("item/agentMessage/delta", {"delta": f"DECISION {decision}. "})
            if decision == "cancel":
                notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "interrupted"}})
                waiting_approval_turn = None
                continue
            if decision in ("accept", "acceptForSession"):
                notify("item/completed", {"item": {"id": "cmd-1", "type": "commandExecution", "status": "completed", "aggregatedOutput": "ok"}})
                notify("item/agentMessage/delta", {"delta": "Codex Approved."})
            else:
                notify("item/completed", {"item": {"id": "cmd-1", "type": "commandExecution", "status": "failed", "aggregatedOutput": "declined"}})
                notify("item/agentMessage/delta", {"delta": "Codex Declined."})
            notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "completed"}})
            waiting_approval_turn = None
            continue

        if method and method == os.environ.get("FAKE_CODEX_FAILS"):
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32000, "message": f"{method} does not work today"}})
        elif method == "initialize":
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"userAgent": "FakeCodex/1.0"}})
        elif method == "initialized":
            continue
        elif method in ("thread/start", "thread/resume"):
            if params.get("threadId"):
                thread_id = params["threadId"]
            rights = {"approvalPolicy": params.get("approvalPolicy"), "sandbox": {"type": kinds.get(params.get("sandbox"))}, "approvalsReviewer": params.get("approvalsReviewer", "auto_review")}
            rights.update(json.loads(os.environ.get("FAKE_CODEX_GIVES", "{}")))
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"thread": {"id": thread_id}, "model": "gpt-5.3-codex", **rights}})
        elif method == "model/list":
            send({
                "jsonrpc": "2.0",
                "id": msg_id,
                "result": {
                    "data": [
                        {"id": "gpt-5.3-codex", "displayName": "GPT-5.3 Codex"},
                        {"id": "gpt-5.3-codex-mini", "displayName": "GPT-5.3 Codex Mini"},
                    ]
                },
            })
        elif method == "turn/interrupt" and not params.get("turnId"):
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32600, "message": "missing field `turnId`"}})
        elif method == "turn/interrupt":
            send({"jsonrpc": "2.0", "id": msg_id, "result": {}})
            if waiting_approval_turn:
                notify("turn/completed", {"turn": {"id": waiting_approval_turn, "status": "interrupted"}})
                waiting_approval_turn = None
        elif method == "turn/start":
            turn_seq += 1
            turn_id = f"turn-{turn_seq}"
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"turn": {"id": turn_id, "status": "inProgress"}}})
            items = params.get("input") or []
            text = "\n".join(it.get("text", "") for it in items if isinstance(it, dict) and it.get("type") == "text")

            if "ask_perm" in text:
                waiting_approval_turn = turn_id
                notify("item/started", {"item": {"id": "cmd-1", "type": "commandExecution", "command": "dir"}})
                send({
                    "jsonrpc": "2.0",
                    "id": 8001,
                    "method": "item/commandExecution/requestApproval",
                    "params": {"threadId": thread_id, "turnId": turn_id, "itemId": "cmd-1", "command": "dir", "reason": "Run shell command"},
                })
                continue

            if "ask_edit" in text:
                waiting_approval_turn = turn_id
                changes = [{"path": "notes.txt", "kind": {"type": "update"}, "diff": "-alpha\n+gamma"}]
                notify("item/started", {"item": {"id": "edit-1", "type": "fileChange", "changes": changes}})
                send({
                    "jsonrpc": "2.0",
                    "id": 8002,
                    "method": "item/fileChange/requestApproval",
                    "params": {"threadId": thread_id, "turnId": turn_id, "itemId": "edit-1", "reason": "Change a file"},
                })
                continue

            if "ask_unknown" in text:
                waiting_approval_turn = turn_id
                send({"jsonrpc": "2.0", "id": 8003, "method": "item/tool/call", "params": {"threadId": thread_id, "turnId": turn_id, "tool": "x"}})
                continue

            if "go_slow" in text:
                waiting_approval_turn = turn_id  # until it is interrupted
                notify("item/agentMessage/delta", {"delta": "Codex works on it"})
                continue

            notify("item/reasoning/summaryTextDelta", {"delta": "Codex thinking..."})
            if "show_rights" in text:
                reply = f"RIGHTS {rights['approvalPolicy']} {rights['sandbox']['type']} {rights['approvalsReviewer']}"
            elif "show_env" in text:
                reply = f"CODEX_ENV={os.environ.get('CODEX_HOME', '')}"
            elif "[Conversation handoff from" in text:
                reply = f"CODEX_HANDOFF_OK: {text.splitlines()[0]}"
            else:
                reply = f"Codex reply: {text.strip()}"
            notify("item/agentMessage/delta", {"delta": reply})
            notify("turn/completed", {"turn": {"id": turn_id, "status": "completed"}, "tokenUsage": {"inputTokens": 42, "outputTokens": 12}})


if __name__ == "__main__":
    main()
