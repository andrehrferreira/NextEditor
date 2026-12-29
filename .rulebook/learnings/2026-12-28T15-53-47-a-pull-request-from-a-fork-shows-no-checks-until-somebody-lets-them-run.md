# A pull request from a fork shows no checks until somebody lets them run
**Source**: manual
**Date**: 2026-12-28
**Technique**: review-pull-request
**Check**: gh run list --json name,conclusion shows no action_required for the head of the pull request before the merge
Cause: GitHub holds the workflows of a fork as action_required, so the pull request looks as if it had no checks and MERGEABLE says nothing about tests. Fix: read the changes to workflows, build files, scripts and hooks first, then approve the runs with gh api -X POST repos/OWNER/REPO/actions/runs/ID/approve, and wait for them before the merge.