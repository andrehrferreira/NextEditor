## 1. Implementation
- [ ] 1.1 Link interface with the Claude link behind it — open: in pull request 3 (agent_link.h); its Claude adapter must also copy schema, role, savesTokens, hasHourCache and variables
- [ ] 1.2 Agent Client Protocol link, tried with Gemini, Kimi and opencode — open: in pull request 3, tried with a fake agent only (test_acp_link_turn_and_permission_approval); its README calls Gemini, Kimi and opencode planned
- [ ] 1.3 Codex app-server link — open: in pull request 3 (test_codex_app_server_turn_and_approval); a change of mode does not reach Codex
- [ ] 1.4 Accounts of each provider, each in its own folder, without reading credentials — open: in pull request 3 (test_provider_isolated_account_folder_sets_env); one window wipes the accounts of another, and that of Antigravity is partial
- [ ] 1.5 Handoff between providers from the timeline — open: in pull request 3: test_handoff_from_acp_to_codex_carries_timeline_context
- [ ] 1.6 Add an ACP agent by configuration — open: in pull request 3: test_custom_acp_agent_from_setting
- [ ] 1.7 Tests with a fake agent for each protocol — open: in pull request 3: fake_acp.py, fake_codex.py, fake_agy.py; missing the faults of zig-out/pr3/review.md

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
