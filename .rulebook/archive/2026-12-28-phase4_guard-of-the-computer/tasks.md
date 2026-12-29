## 1. Implementation
- [x] 1.1 All agents, builds and tests share one ceiling of processor, memory and programs (edcbfa7; test_ceiling.CeilingTest)
- [x] 1.2 A program cannot leave or change that fence (test_ceiling.FenceTest)
- [x] 1.3 When memory or Windows gives out, the programs of the agents work slower, and then the one that grew most ends (1ca6c11; test_guard.RulesTest, test_guard.GuardTest)
- [x] 1.4 A program of the person, Claude Code and the editor never end (1ca6c11; test_guard.EndTest)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (docs/specs/agent-ceiling.md; agent-cpu-limit.md in .rulebook/changes, guard-of-the-agents.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
