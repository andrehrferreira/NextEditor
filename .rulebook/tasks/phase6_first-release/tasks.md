## 1. Implementation
- [x] 1.1 GitHub Actions: build and tests on Windows
- [x] 1.2 Release zip with SHA-256
- [ ] 1.3 nextupdate downloads, checks and installs a release — open: nextupdate.exe installs a build of this computer; nothing downloads a release, and there is no release yet
- [ ] 1.4 Speed and memory measured against VS Code and published in the docs — open: scripts/compare_vscode.py is ready and was not run, because it needs a computer at rest for 12 minutes and the release build (zig build release -Dtarget=x86_64-windows-gnu). Its parts were tried on 2026-12-30 with a program without a window; the two editors were not opened. Then: run it, put its table in the docs
- [x] 1.5 README with pictures (docs/images, six pictures in README.md)

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [ ] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [ ] 2.2 Write tests covering the new behavior
- [ ] 2.3 Run tests and confirm they pass
