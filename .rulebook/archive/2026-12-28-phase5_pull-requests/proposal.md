# Proposal: phase5_pull-requests

## Why
The operator looks at the PRs of GitHub and the MRs of a GitLab by hand each day, and asks for each review and each merge by hand.

## What Changes
A list, a page and notices for the ready PRs of the chosen repositories, a review by Claude on a fixed commit after a click, a draft of the comments, and a merge by the editor when the review is clean and the checks pass, as in docs/specs/pull-requests.md. Owns src/pulls/, tests/test_pull_requests.py and tests/fake_forge.py.

## Impact
- Affected specs: docs/specs/pull-requests.md
- Affected code: src/pulls/, the bars, the side bar, claude_link and conversation for a restricted review
- Breaking change: NO
- User benefit: The daily round of reviews and merges is one click for each PR
