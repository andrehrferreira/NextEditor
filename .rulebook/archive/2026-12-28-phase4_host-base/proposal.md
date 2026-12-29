# Proposal: phase4_host-base

## Why
The assistant and the AI services need one process for the user that is alive without a window, and an editor that crashes must not take their work with it.

## What Changes
nexthost.exe with its pipe, the state of the windows, the events, the interface of the parts, the start, the end and the replacement, as in docs/specs/nexthost.md and docs/decisions/0007-one-host-for-the-user.md. Owns src/nexthost/ (files at its root), src/remote/host_link.*, src/remote/host_operations.cpp, tests/test_host.py, and alone changes build.zig, settings/, src/remote/channel.*, src/remote/operations.cpp, src/app/main.cpp, src/update/, python/nexteditor_mcp.py and the status bar. Item 1 is the first commit: the assistant and the services build on it.

## Impact
- Affected specs: none
- Affected code: none
- Breaking change: NO
- User benefit: none
