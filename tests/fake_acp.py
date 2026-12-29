"""Fake generic Agent Client Protocol (ACP) CLI for NextEditor tests.

Speaks ACP v1 JSON-RPC 2.0 over stdio using `configOptions` (the schema used by OpenCode,
Gemini, Kimi, and other standard ACP agents).

FAKE_ACP_MODES, a JSON object, changes its modes: "now" is the one it starts in, "all" are their ids, "refuses" are those that it does not take,
"with_model" is the one that a change of the model brings, and "old" tells them as `modes` with session/set_mode, without an option.
FAKE_ACP_FAILS names a method that answers with an error, FAKE_ACP_SESSION is the id of a new session, and FAKE_ACP_HISTORY an old answer that
session/load says again. The prompts show_mode, show_session, go_<mode>, ask_perm, ask_ways, ask_always and ask_box have answers of their own.
"""
import json
import os
import sys


def send(obj):
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def notify_update(session_id, update):
    send({"jsonrpc": "2.0", "method": "session/update", "params": {"sessionId": session_id, "update": update}})


def main():
    session_id = os.environ.get("FAKE_ACP_SESSION", "acp-ses-1")
    pending_prompt_id = None
    pending_text = ""
    modes = {"now": "build", "all": ["build", "plan"], "refuses": [], "with_model": "", "old": False, **json.loads(os.environ.get("FAKE_ACP_MODES", "{}"))}
    about = {"build": "Default build mode", "plan": "Read-only planning mode"}

    def mode_option():
        choices = [{"value": each, "name": each.capitalize(), "description": about.get(each, "")} for each in modes["all"]]
        return {"id": "mode", "name": "Session Mode", "category": "mode", "type": "select", "currentValue": modes["now"], "options": choices}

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

        # Response to our session/request_permission
        if not method and msg_id is not None and pending_prompt_id is not None:
            answer = (msg.get("result") or {}).get("outcome") or {}
            outcome = answer.get("outcome", "cancelled")
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": f"CHOICE {answer.get('optionId', outcome)}. "}})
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
            send({"jsonrpc": "2.0", "id": msg_id, "error": {"code": -32000, "message": f"{method} does not work today"}})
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
            if params.get("sessionId"):
                session_id = params["sessionId"]
            if method == "session/load" and os.environ.get("FAKE_ACP_HISTORY"):
                notify_update(session_id, {"sessionUpdate": "user_message_chunk", "content": {"type": "text", "text": "old question"}})
                notify_update(session_id, {"sessionUpdate": "tool_call", "toolCallId": "old-1", "title": "Read", "rawInput": {}})
                notify_update(session_id, {"sessionUpdate": "tool_call_update", "toolCallId": "old-1", "status": "completed"})
                notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": os.environ["FAKE_ACP_HISTORY"]}})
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
                            "options": [
                                {"value": "acp/fast", "name": "ACP Fast"},
                                {"value": "acp/pro", "name": "ACP Pro"},
                            ],
                        },
                        *([] if modes["old"] else [mode_option()]),
                    ],
                    **({"modes": {"currentModeId": modes["now"], "availableModes": [{"id": each, "name": each.capitalize()} for each in modes["all"]]}} if modes["old"] else {}),
                },
            })
            notify_update(session_id, {
                "sessionUpdate": "available_commands_update",
                "availableCommands": [{"name": "review", "description": "Review changes"}],
            })
        elif method == "session/set_config_option" and params.get("configId") == "mode":
            if params.get("value") in modes["all"] and params["value"] not in modes["refuses"]:
                modes["now"] = params["value"]
                send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option()]}})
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
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"configOptions": [mode_option()]}})
        elif method in ("session/set_config_option", "session/set_model"):
            send({"jsonrpc": "2.0", "id": msg_id, "result": {}})
        elif method == "session/cancel":
            if pending_prompt_id is not None:
                send({"jsonrpc": "2.0", "id": pending_prompt_id, "result": {"stopReason": "cancelled"}})
                pending_prompt_id = None
        elif method == "session/prompt":
            blocks = params.get("prompt") or []
            pending_text = "\n".join(b.get("text", "") for b in blocks if isinstance(b, dict) and b.get("type") == "text")
            if "go_" in pending_text:
                modes["now"] = pending_text.split("go_")[1].split()[0]
                notify_update(session_id, {"sessionUpdate": "config_option_update", "configOptions": [mode_option()]})
            if any(each in pending_text for each in ("ask_ways", "ask_always", "ask_box")):
                pending_prompt_id = msg_id
                is_box = "ask_box" in pending_text  # a tool with the name of a box of the editor
                call = {"toolCallId": "acp-tc-1", "title": "ExitPlanMode" if is_box else "Which way?", "kind": "edit", "rawInput": {"path": "notes.txt"}}
                ways = [("allow_once", "Fast"), ("allow_once", "Safe"), ("allow_once", "Safe")]
                if is_box or "ask_always" in pending_text:
                    ways = [("allow_once" if is_box else "allow_always", "Yes")]
                options = [{"optionId": f"way-{at}", "kind": kind, "name": name} for at, (kind, name) in enumerate([*ways, ("reject_once", "No")])]
                notify_update(session_id, {"sessionUpdate": "tool_call", **call})
                send({"jsonrpc": "2.0", "id": 9002, "method": "session/request_permission", "params": {"sessionId": session_id, "toolCall": call, "options": options}})
                continue
            if "ask_perm" in pending_text:
                pending_prompt_id = msg_id
                notify_update(session_id, {"sessionUpdate": "tool_call", "toolCallId": "acp-tc-1", "title": "Bash", "rawInput": {"command": "echo hi"}})
                send({
                    "jsonrpc": "2.0",
                    "id": 9001,
                    "method": "session/request_permission",
                    "params": {
                        "sessionId": session_id,
                        "toolCall": {"toolCallId": "acp-tc-1", "title": "Bash", "rawInput": {"command": "echo hi"}},
                        "options": [
                            {"optionId": "allow_once", "kind": "allow_once", "name": "Allow"},
                            {"optionId": "reject_once", "kind": "reject_once", "name": "Reject"},
                        ],
                    },
                })
                continue

            notify_update(session_id, {"sessionUpdate": "agent_thought_chunk", "content": {"type": "text", "text": "Thinking via ACP."}})
            if "show_mode" in pending_text:
                reply = f"MODE {modes['now']}"
            elif "show_session" in pending_text:
                reply = f"SESSION {params.get('sessionId')}"
            elif "show_env" in pending_text:
                reply = f"ENV={os.environ.get('OPENCODE_CONFIG_DIR', '')}"
            elif "[Conversation handoff from" in pending_text:
                reply = f"HANDOFF_OK: {pending_text.splitlines()[0]}"
            else:
                reply = f"ACP reply: {pending_text.strip()}"
            notify_update(session_id, {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": reply}})
            send({"jsonrpc": "2.0", "id": msg_id, "result": {"stopReason": "end_turn"}})


if __name__ == "__main__":
    main()
