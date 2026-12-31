"""Fake Antigravity ACP stdio server for NextEditor E2E tests.

Speaks the subset of ACP JSON-RPC 2.0 used by src/agent/acp_link.cpp, and the subcommands used by src/agent/agy_link.cpp.
Supports:
  fake_agy.py acp --stdio [--gemini-dir <dir>] [--app-data-dir <dir>] [--dangerously-skip-permissions]
FAKE_AGY_SEEN names a file that gets the arguments of each run, one line of JSON each.

Prompt text keywords select deterministic test scenarios:
  - "cancel_me"      : waits for session/cancel instead of completing immediately
  - "error_limit"    : returns JSON-RPC error RESOURCE_EXHAUSTED: quota exceeded
  - "error_login"    : returns JSON-RPC error UNAUTHENTICATED: not logged in
  - "meta_usage"     : returns usage inside _meta.antigravity.turnUsage only
  - "late_title"     : the default, with the title of the session three seconds later
  - "second_turn"    : completes immediately with "Second reply"
  - (default)        : streams thought, text, tool_call, permission request,
                       tool_call_update, usage_update, text, and result

Session load keywords:
  - sessionId == "missing-session" : returns JSON-RPC error so AcpLink falls back to session/new
"""

from __future__ import annotations

import json
import os
import sys
import time


def emit(obj: dict) -> None:
    sys.stdout.write(json.dumps(obj) + "\n")
    sys.stdout.flush()


def notify(session_id: str, update: dict) -> None:
    emit(
        {
            "jsonrpc": "2.0",
            "method": "session/update",
            "params": {"sessionId": session_id, "update": update},
        }
    )


def prompt_text(params: dict) -> str:
    blocks = params.get("prompt") or []
    parts = []
    for block in blocks:
        if isinstance(block, dict) and block.get("type") == "text":
            parts.append(str(block.get("text") or ""))
    return " ".join(parts)


def note(file: str, line: str) -> None:
    """Adds a line in one step. Several of these run at once, and on Windows the mode "a" of Python looks for the end first and writes
    then, so one writes over the other."""
    if os.name != "nt":
        with open(file, "a", encoding="utf-8") as out:
            out.write(line)
        return
    import ctypes
    import msvcrt

    append_only, shared, open_always = 4, 7, 4
    create = ctypes.WinDLL("kernel32", use_last_error=True).CreateFileW
    create.restype, create.argtypes = ctypes.c_void_p, [ctypes.c_wchar_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p]
    opened = create(file, append_only, shared, None, open_always, 0, None)
    if opened in (None, ctypes.c_void_p(-1).value):
        raise ctypes.WinError(ctypes.get_last_error())
    out = msvcrt.open_osfhandle(opened, os.O_APPEND | os.O_BINARY)
    try:
        os.write(out, line.encode("utf-8"))
    finally:
        os.close(out)


def main() -> int:
    cli_args = sys.argv[1:]
    if seen := os.environ.get("FAKE_AGY_SEEN"):
        note(seen, json.dumps(cli_args) + "\n")
    if cli_args and cli_args[0] in ("login", "logout"):
        return 0
    if cli_args and cli_args[0] == "models":
        sys.stdout.write("fake-model-a\tFake Model A\nfake-model-b\tFake Model B\n")
        return 0
    if cli_args and cli_args[0] == "usage":
        sys.stdout.write(
            "Gemini Models\tWeekly Limit Remaining\t80%\t2026-12-31T00:00:00Z\n"
            "Gemini Models\tFive Hour Limit Remaining\t95%\t2026-12-28T12:00:00Z\n"
        )
        return 0
    if cli_args[:2] == ["mcp", "list"]:
        sys.stdout.write("NAME       TYPE   STATUS   COMMAND/URL\nrulebook   stdio  enabled  rulebook-mcp\n")
        return 0
    if cli_args[:2] == ["conversations", "list"]:
        sys.stdout.write(
            "Saved conversations: 1 (total 1.0 MB)\n\n"
            "ID                                    SIZE    MODIFIED          STATUS  TITLE\n"
            "00000000-0000-0000-0000-000000000001  1.0 MB  2026-12-28 04:00  idle    Fake History Chat\n"
        )
        return 0
    if "-p" in cli_args:
        if "--disable-slash-commands" in cli_args:
            sys.stdout.write("Fake Generated Title\n")
        else:
            sys.stdout.write("Fake side answer.\n")
        return 0

    session_id = "fake-session-001"
    current_mode = "default"
    current_model = "fake-model-a"
    pending_prompt_id = None
    received_methods: list[str] = []

    for raw in sys.stdin:
        raw = raw.strip()
        if not raw:
            continue
        try:
            msg = json.loads(raw)
        except json.JSONDecodeError:
            continue

        method = msg.get("method")
        rpc_id = msg.get("id")
        params = msg.get("params") or {}

        if method:
            received_methods.append(method)

        if method == "initialize":
            emit(
                {
                    "jsonrpc": "2.0",
                    "id": rpc_id,
                    "result": {
                        "protocolVersion": 1,
                        "agentInfo": {"name": "fake-agy", "version": "1.0"},
                    },
                }
            )
            continue

        if method == "session/load":
            requested = params.get("sessionId") or ""
            if requested == "missing-session":
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": rpc_id,
                        "error": {"code": -32004, "message": "Session not found"},
                    }
                )
                continue
            session_id = requested or session_id
            emit(
                {
                    "jsonrpc": "2.0",
                    "id": rpc_id,
                    "result": {
                        "sessionId": session_id,
                        "models": {
                            "currentModelId": current_model,
                            "availableModels": [
                                {"modelId": "fake-model-a", "name": "Fake Model A"},
                                {"modelId": "fake-model-b", "name": "Fake Model B"},
                            ],
                        },
                        "modes": {
                            "currentModeId": current_mode,
                            "availableModes": [
                                {"id": "default", "name": "Default", "description": "Ask first"},
                                {"id": "accept-edits", "name": "Accept edits", "description": "Auto edit"},
                                {"id": "plan", "name": "Plan", "description": "Plan only"},
                            ],
                        },
                    },
                }
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "available_commands_update",
                    "availableCommands": [
                        {"name": "review", "description": "Review changes", "input": {"hint": "[file]"}},
                    ],
                },
            )
            continue

        if method == "session/new":
            emit(
                {
                    "jsonrpc": "2.0",
                    "id": rpc_id,
                    "result": {
                        "sessionId": session_id,
                        "models": {
                            "currentModelId": current_model,
                            "availableModels": [
                                {"modelId": "fake-model-a", "name": "Fake Model A"},
                                {"modelId": "fake-model-b", "name": "Fake Model B"},
                            ],
                        },
                        "modes": {
                            "currentModeId": current_mode,
                            "availableModes": [
                                {"id": "default", "name": "Default", "description": "Ask first"},
                                {"id": "accept-edits", "name": "Accept edits", "description": "Auto edit"},
                                {"id": "plan", "name": "Plan", "description": "Plan only"},
                            ],
                        },
                    },
                }
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "available_commands_update",
                    "availableCommands": [
                        {"name": "review", "description": "Review changes", "input": {"hint": "[file]"}},
                    ],
                },
            )
            continue

        if method == "session/set_model":
            current_model = params.get("modelId") or current_model
            emit({"jsonrpc": "2.0", "id": rpc_id, "result": {}})
            continue

        if method == "session/set_mode":
            current_mode = params.get("modeId") or current_mode
            notify(session_id, {"sessionUpdate": "current_mode_update", "currentModeId": current_mode})
            emit({"jsonrpc": "2.0", "id": rpc_id, "result": {}})
            continue

        if method == "session/set_config_option":
            emit({"jsonrpc": "2.0", "id": rpc_id, "result": {}})
            continue

        if method == "session/cancel":
            if pending_prompt_id is not None:
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": pending_prompt_id,
                        "result": {"stopReason": "cancelled"},
                    }
                )
                pending_prompt_id = None
            continue

        if method == "session/prompt":
            pending_prompt_id = rpc_id
            text = prompt_text(params)

            if "error_limit" in text:
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": rpc_id,
                        "error": {"code": -32001, "message": "RESOURCE_EXHAUSTED: quota exceeded"},
                    }
                )
                pending_prompt_id = None
                continue

            if "error_login" in text:
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": rpc_id,
                        "error": {"code": -32002, "message": "UNAUTHENTICATED: not logged in"},
                    }
                )
                pending_prompt_id = None
                continue

            if "cancel_me" in text:
                notify(
                    session_id,
                    {
                        "sessionUpdate": "agent_message_chunk",
                        "content": {"type": "text", "text": "Working on long task..."},
                    },
                )
                continue

            if "meta_usage" in text:
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": rpc_id,
                        "result": {
                            "stopReason": "end_turn",
                            "_meta": {
                                "antigravity": {
                                    "cliArgs": cli_args,
                                    "turnUsage": {
                                        "inputTokens": 200,
                                        "outputTokens": 50,
                                        "totalTokens": 250,
                                    },
                                }
                            },
                        },
                    }
                )
                pending_prompt_id = None
                continue

            if "mode_reset" in text:
                notify(session_id, {"sessionUpdate": "current_mode_update", "currentModeId": "default"})
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": 9002,
                        "method": "session/request_permission",
                        "params": {
                            "sessionId": session_id,
                            "reason": "Need command approval",
                            "toolCall": {
                                "toolCallId": "tc-bash",
                                "title": "Bash",
                                "rawInput": {"command": "echo ok"},
                            },
                            "options": [
                                {"optionId": "allow-once", "kind": "allow_once", "name": "Allow once"},
                                {"optionId": "reject-once", "kind": "reject_once", "name": "Reject"},
                            ],
                        },
                    }
                )
                continue

            if "second_turn" in text:
                notify(
                    session_id,
                    {
                        "sessionUpdate": "agent_message_chunk",
                        "content": {"type": "text", "text": "Second reply"},
                    },
                )
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": rpc_id,
                        "result": {
                            "stopReason": "end_turn",
                            "_meta": {"antigravity": {"cliArgs": cli_args, "receivedMethods": received_methods}},
                        },
                    }
                )
                pending_prompt_id = None
                continue

            if "late_title" in text:
                time.sleep(3)  # the title that the editor asked for is there before
            notify(session_id, {"sessionUpdate": "session_info_update", "title": "Fake ACP Chat"})
            notify(
                session_id,
                {
                    "sessionUpdate": "agent_thought_chunk",
                    "content": {"type": "text", "text": "Thinking..."},
                },
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "agent_message_chunk",
                    "content": {"type": "text", "text": "Checking file."},
                },
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "tool_call",
                    "toolCallId": "tc-1",
                    "title": "Edit",
                    "rawInput": {"file_path": "main.cpp"},
                },
            )
            emit(
                {
                    "jsonrpc": "2.0",
                    "id": 9001,
                    "method": "session/request_permission",
                    "params": {
                        "sessionId": session_id,
                        "reason": "Need edit approval",
                        "toolCall": {
                            "toolCallId": "tc-1",
                            "title": "Edit",
                            "rawInput": {"file_path": "main.cpp"},
                        },
                        "options": [
                            {"optionId": "allow_once_id", "kind": "allow_once", "name": "Allow once"},
                            {"optionId": "allow_always_id", "kind": "allow_always", "name": "Always allow"},
                            {"optionId": "reject_once_id", "kind": "reject_once", "name": "Deny"},
                        ],
                    },
                }
            )
            continue

        # Response to session/request_permission
        if rpc_id in (9001, 9002) and "result" in msg:
            outcome = (msg.get("result") or {}).get("outcome") or {}
            option_id = outcome.get("optionId", "")
            failed = option_id == "reject_once_id" or outcome.get("outcome") == "cancelled"
            notify(
                session_id,
                {
                    "sessionUpdate": "tool_call_update",
                    "toolCallId": "tc-1",
                    "status": "failed" if failed else "completed",
                    "content": [{"type": "text", "text": "denied" if failed else f"ok:{option_id}"}],
                },
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "usage_update",
                    "usage": {
                        "inputTokens": 120,
                        "cachedInputTokens": 30,
                        "outputTokens": 45,
                        "thoughtTokens": 15,
                        "totalTokens": 165,
                        "maxTokens": 100000,
                    },
                },
            )
            notify(
                session_id,
                {
                    "sessionUpdate": "agent_message_chunk",
                    "content": {"type": "text", "text": " Done."},
                },
            )
            if pending_prompt_id is not None:
                emit(
                    {
                        "jsonrpc": "2.0",
                        "id": pending_prompt_id,
                        "result": {
                            "stopReason": "end_turn",
                            "usage": {
                                "inputTokens": 120,
                                "outputTokens": 45,
                                "totalTokens": 165,
                                "maxTokens": 100000,
                            },
                            "_meta": {"antigravity": {"cliArgs": cli_args, "receivedMethods": received_methods}},
                        },
                    }
                )
                pending_prompt_id = None
            continue

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
