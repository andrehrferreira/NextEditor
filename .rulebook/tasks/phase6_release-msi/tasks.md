## 1. Implementation
- [ ] 1.1 The CI is green on the runner (needs the fix of Build and test), because the release waits for it — open: build, lint and tidy are green in run 52446369954 on 0b2b3a5; 7 groups of tests fail there by the slowness of the runner, other ones each time
- [ ] 1.2 One version for all: the tag gives the version to the program, the zip and the MSI; a tag that is not vX.Y.Z fails with a clear message — open: the version is in the programs, crash reports, installer and names, and the check of the tag was tried here with seven tags; missing a tag on GitHub
- [x] 1.3 Choose the tool that makes the MSI: look at its documentation and its license today (WiX and its fee for maintenance, msitools), pin the version, and write the reason in docs/decisions — docs/decisions/0008-wix-installer.md
- [x] 1.4 Definition of the installer: for the user, no administrator, app/current/ inside, nextupdate.exe beside it, the shortcut in the Start menu, the licenses, the icon, and an entry in the installed apps of Windows — run 52446395000 on 0b2b3a5: installed with and without administrator rights, 85 files as in the build, one shortcut, one entry. The entry in HKEY_LOCAL_MACHINE is how Windows Installer does it (docs/specs/release.md)
- [x] 1.5 Install over an older version closes the windows in the right way and keeps the settings and sessions; removing it takes only what it installed — run 52446395000 on 0b2b3a5: "The upgrade closed the open window, and the settings and the session stayed", and after the removal nothing of it was left
- [ ] 1.6 nextupdate.exe works in the installed folder, and what it changes is not undone or left behind by the MSI — open: what an update leaves goes with the removal (run 52394139582 on 5d581ca); missing nextupdate.exe at work in the installed folder
- [ ] 1.7 release.yml: build once, make the zip and the MSI from the same files, a SHA-256 for each, upload as artifacts of the run, and publish only for a tag — open: MSI and zip of the same files, the zip of the symbols, a SHA-256 for each and the artifact are proven by run 52446395000 on 0b2b3a5; missing the draft of a tag
- [x] 1.8 workflow_dispatch: the same run by hand gives the artifacts and publishes nothing — run 52394139582 on 5d581ca: artifact NextEditor-0.1.0-windows-x64 of 78.6 MB, nothing published
- [ ] 1.9 Signature: without a certificate Windows warns when the MSI is opened. A certificate costs money, so it is the decision of the owner; leave the step ready, off without the secret — open: the owner decided on 2026-12-28 to go without a certificate for now, README.md says what Windows shows; release.yml has no step for it
- [x] 1.10 Proof on the runner: install the MSI without questions, open the editor hidden, check its version and the shortcut, install a newer one over it, remove it, and see that nothing of it stays — run 52446395000 on 0b2b3a5, by tools/installer/try_installer.ps1, with and without administrator rights; an older version is refused
- [x] 1.11 Update or create documentation covering the implementation (docs/specs/release.md, README with how to install, a rulebook changelog add fragment) — docs/specs/release.md, README.md, .rulebook/changes/installer-and-release.md
- [x] 1.12 Write tests covering the new behavior — try_installer.ps1, the step that reads a crash report with the symbols, and tests/test_reports.py; the first two ran in run 52446395000 on 0b2b3a5
- [ ] 1.13 Run tests and confirm they pass

## 2. Tail (docs + tests — check or waive with tailWaiver)
- [x] 2.1 Update or create documentation covering the implementation (user-visible change: a `rulebook changelog add` fragment, never CHANGELOG.md edits)
- [x] 2.2 Write tests covering the new behavior (1.12)
- [ ] 2.3 Run tests and confirm they pass
