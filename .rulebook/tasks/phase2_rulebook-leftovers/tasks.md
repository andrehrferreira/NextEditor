## 1. Implementation
- [x] 1.1 The editor finds out if the open folder has the rulebook and installs it when it does not, with a setting for always, ask or never — proof: test_rulebook.SettingTest (3 tests with a stand-in program, each fails under the other two positions) and test_rulebook.PlaceTest (was 1.2 of phase2_learning-and-rulebook)
- [ ] 1.2 The agent of any provider gets the directives and the lessons that fit the request — open: the text is made and tested (AgentBrief), but nothing in src/agent gives it to a provider without hooks (was 1.3 of phase2_learning-and-rulebook)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
