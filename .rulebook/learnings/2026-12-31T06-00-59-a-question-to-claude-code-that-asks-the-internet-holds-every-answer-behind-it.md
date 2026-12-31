# A question to Claude Code that asks the internet holds every answer behind it
**Source**: manual
**Date**: 2026-12-31
**Technique**: native-editor
**Check**: test_agent ProgramTest.test_slow_answer_about_the_limits_holds_no_turn_back; for a new control request: zig-out/hook-late/meters.py with LOGIN=1 ASK=<request>
Cause: Claude Code reads its stdin one request at a time. get_usage waits for the internet, and meanwhile it reads no answer of the editor: hooks with a limit of 10 s failed although the editor had answered in 0.1 ms. MCP tools use another pipe and went on, which hid it. Fix: over the pipe of a conversation ask only what Claude Code knows by itself (get_context_usage, mcp_status); anything that needs the internet goes in a process of its own (Accounts::AskUsage).