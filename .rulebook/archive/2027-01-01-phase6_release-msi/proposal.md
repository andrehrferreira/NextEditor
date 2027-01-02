# Proposal: phase6_release-msi

## Why
Asked by the owner on 2026-12-27: a release has to give the build as an artifact of the release and an MSI. Today .github/workflows/release.yml makes a zip with its SHA-256 when a tag v* is pushed, but it has never run, there is no installer, and it needs the CI, whose "Build and test" fails on the runner.

## What Changes
A tag v* gives a GitHub release with two downloads of the same build: the zip that exists today and an MSI, each with its SHA-256. The MSI installs for the user, without administrator, into a folder with app/current/ as nextupdate.exe expects (docs/specs/update-and-reopen.md), makes the shortcut in the Start menu, takes the version of the tag, goes over an older version and can be removed from the settings of Windows. What the editor remembers in %APPDATA%/NextEditor stays when it is removed. The workflow can also be started by hand, without a tag: then the zip and the MSI are artifacts of the run and nothing is published, so that it can be tried before the first release.

## Impact
- Affected specs: docs/specs/update-and-reopen.md, a new docs/specs/release.md
- Affected code: .github/workflows/release.yml, a folder for the definition of the installer, build.zig and src/update for the version
- Breaking change: NO
- User benefit: Install the editor with two clicks, on any PC, and find it in the search of Windows
