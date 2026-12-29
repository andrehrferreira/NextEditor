## 1. Implementation
- [x] 1.1 Typed once in the editor, for push, pull and fetch, also in the terminal and by the agents (cbb2bdd; test_ssh.SshVaultTest)
- [x] 1.2 It stays for 24 hours in every window, also after a restart, encrypted by Windows for the user (edcbfa7; test_ssh.SshFileTest)
- [x] 1.3 An agent cannot answer the question for the passphrase (test_ssh.SshVaultTest: test_agent_is_kept_out)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/ssh-keys.md; ssh-key-24-hours.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
