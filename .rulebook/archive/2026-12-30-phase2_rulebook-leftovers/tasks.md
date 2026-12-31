## 1. Implementation
- [x] 1.1 The editor finds out if the open folder has the rulebook and installs it when it does not, with a setting for always, ask or never — proof: test_rulebook.SettingTest (3 tests with a stand-in program, each fails under the other two positions) and test_rulebook.PlaceTest (was 1.2 of phase2_learning-and-rulebook)
- [x] 1.2 The agent of any provider gets the directives and the lessons that fit the request — proof: `test_providers.MultiProviderTest` (`test_provider_without_agents_file_gets_directives_once`, `test_provider_with_agents_file_skips_duplicate_directives`, `test_provider_gets_rulebook_brief_when_installed`) and `test_rulebook.BriefTest`

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: `docs/specs/learning-and-memory.md` and `.rulebook/changes/non-claude-agent-brief.md`)
- [x] 2.2 Write tests covering the new behavior (`tests/fake_codex.py`, `tests/test_providers.py`: 3 new tests in `MultiProviderTest`)
- [x] 2.3 Run tests and confirm they pass (`python scripts/test.py providers rulebook`: 51 tests in 34 s, all passed — `test_rulebook`: 20/20 across 6 classes; `test_providers`: 31/31 across 2 classes)
