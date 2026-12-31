## 1. Implementation
- [x] 1.1 Link interface with the Claude link behind it (ClaudeLinkAdapter gives the whole start to ClaudeLink; every test of test_agent goes through it)
- [ ] 1.2 Agent Client Protocol link, tried with Gemini, Kimi and opencode — open: the link is there and has its tests (test_links.AcpTest, with a fake agent); no real agent was tried in a conversation yet, so kOthersAreReady stays false. It no longer holds Codex back, which has kIsCodexReady
- [x] 1.3 Codex app-server link (test_links.CodexTest, with a fake Codex; a change of mode, a stop and a request that it does not know included)
- [x] 1.4 Accounts of each provider, each in its own folder, without reading credentials (test_provider_isolated_account_folder_sets_env, ProvidersOfTwoWindowsTest, test_agy_ui: with another account no subcommand runs)
- [x] 1.5 Handoff between providers from the timeline (test_handoff_from_acp_to_codex_carries_timeline_context, test_handoff_is_a_record_where_nobody_else_speaks_as_the_person)
- [x] 1.6 Add an ACP agent by configuration (test_custom_acp_agent_from_setting)
- [x] 1.7 Tests with a fake agent for each protocol (fake_acp.py, fake_codex.py, fake_agy.py; the faults of the review of pull request 3 have tests)
- [ ] 1.8 Try Codex and one ACP agent for real: the question at Esc, the modes, the account; then switch them on (kOthersAreReady, and kIsCodexReady for Codex alone) — open. Codex 0.180.0 is proven through its link and in a hidden window (2026-12-29, docs/decisions/0003): the trust, commands and file edits with yes and no, read only, auto, Esc, a helper, the conversation after a restart, a handoff, an account without a login. Not yet for Codex: the sandbox `elevated` and a second account that is logged in. Codex is switched on since 2026-12-29, by the word of the owner. No ACP agent had a conversation yet

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
