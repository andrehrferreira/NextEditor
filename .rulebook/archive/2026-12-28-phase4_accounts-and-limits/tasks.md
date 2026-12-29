## 1. Implementation
- [x] 1.1 Accounts are added, named, ordered and logged out, each in a folder of its own (cbb2bdd; test_agent.AccountTest)
- [x] 1.2 Each project keeps its account, also with several windows (cbb2bdd; test_agent.ProjectAccountTest)
- [x] 1.3 At a limit one click goes on from the middle of the answer, and nothing changes by itself unless the person turns it on (test_agent.LimitTest, test_agent.AutomaticAccountTest, test_agent.LastAccountTest)
- [x] 1.4 A login that was not finished opens again or is canceled (edcbfa7; test_login_that_waits_opens_again_and_the_old_one_ends)
- [x] 1.5 The agents come along to the other account (1ca6c11; test_they_come_along_to_another_account_and_back)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits) (CHANGELOG.md (One account for each project); work-column-and-login.md in .rulebook/changes, agents-come-along-to-another-account.md in .rulebook/changes)
- [x] 2.2 Write tests covering the new behavior (each line above names its test, or says that it has none)
- [x] 2.3 Run tests and confirm they pass (937 tests passed before the push of 5d581ca on 2026-12-28, zig-out/gate/push.log; three groups only the second time, see phase3_workbench-leftovers 1.5)
