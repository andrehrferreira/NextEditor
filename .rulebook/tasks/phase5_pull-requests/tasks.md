## 1. Implementation
- [x] 1.1 Reader: ready PRs of the chosen repositories through gh and glab, on another thread, one window for all, with tests/fake_forge.py
- [x] 1.2 List in the side bar, page, choice of repositories, numbers in the bars, and notices without repetition, with pictures
- [x] 1.3 Review by Claude on a fixed commit, with reading tools only and an answer in a fixed form
- [x] 1.4 Draft of the comments, and sending them after the click
- [x] 1.5 Merge with all the stops, only after the click of the person, refused to agents: the buttons do nothing while an agent moves the mouse, the commit is read again after the diff, and only the reviewed commit is approved or merged. The approval in the name of the person, always given by the click, after a clean review and only for the reviewed commit; taken back when a new commit comes before the merge; stopped with the reason when it is the PR of the person, there is no permission or others are missing
- [x] 1.6 What was going on goes on after a restart, never merged or sent twice

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
