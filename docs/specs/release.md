# Release

## Goal

A tag gives an installer (MSI) and a zip of the same build, tried on a clean computer before anybody downloads them.

## What the person gets

| File | What it is |
|------|------------|
| `NextEditor-<version>-windows-x64.msi` | Installs for the person, without the administrator |
| `NextEditor-<version>-windows-x64.zip` | The same files. The editor in it updates itself and writes its shortcut, as the installed one does |
| `SHA256SUMS.txt` | The SHA-256 of both |

The installer makes this:

| What | Where |
|------|-------|
| The editor | `%LOCALAPPDATA%\Programs\NextEditor\app\current\`, with the licenses |
| The updater | `app\nextupdate.exe`, outside of the folder that it changes ([update-and-reopen](update-and-reopen.md)) |
| The shortcut | `NextEditor.lnk` in the Start menu of the person. It has the name, program, folder and ID that the editor gives to its own, so the editor corrects that one and there is never a second |
| The entry in the installed apps | With the version and the icon |

- **A new version over an old one** takes the old one out first. The same version can be installed again, and an older one is refused.
- **Removing it** takes the whole `app\`, also what an update of the editor put there. Settings and sessions in `%APPDATA%\NextEditor` stay.

## How to make it here

```powershell
zig build release -Dtarget=x86_64-windows-gnu
dotnet build tools/installer/NextEditor.wixproj -c Release
```

The first line writes `zig-out/release`, emptied before. Without the target, Zig builds for the processor of this computer, and the program can fail on others, so the step refuses. The second needs the .NET SDK, gets WiX from NuGet and writes `zig-out/installer`.

## The workflow

`.github/workflows/release.yml` builds without a cache, makes the installer, and then on the runner:

1. installs it and compares every file with the build
2. opens the installed editor, hidden, and waits until its window is ready
3. looks for one shortcut and one entry with the right version
4. removes it, and looks that only the settings stayed

| Started by | Checks of the CI | Result |
|------------|------------------|--------|
| A tag `v<version>` | Have to pass first | A **draft** of the release, with the text of `.github/release-notes.md` |
| Hand | Not awaited | The files are the artifact of the run, for 14 days. Nothing is published |

To make a version: raise it in `build.zig.zon`, collect the changelog, start the workflow by hand and try the installer, push the tag, read the draft and publish it. A tag that is not the version of `build.zig.zon` fails.

## The tool

WiX 5.0.2, seen on 2026-12-28:

| | |
|---|---|
| License | [MS-RL](https://www.nuget.org/packages/WixToolset.Sdk/5.0.2). It is only a tool of the build |
| Fee | None. [The fee started with WiX 6](https://docs.firegiant.com/wix/osmf/faq/): from 10 dollars a month, for who earns money with what it makes and has 10,000 dollars or more of revenue in a year |
| Support | [WiX 3, 4 and 5 are out of community support](https://www.firegiant.com/blog/2025/2/6/wix-v3-and-wix-v4-are-no-longer-in-community-support/), so a flaw found in it is corrected only for who pays |

## Not done yet

- **Signature.** Without a certificate Windows warns when the installer is opened.
- **The version in the program itself.** Only the installer and the names of the files have it.
- **What the person turned on in the editor** stays in Windows after the removal: the menu of the Explorer and the command `next` (`--register`), the bridge of Chrome, and the start with Windows.
- **The host** ([nexthost](nexthost.md)) runs from a copy in `%APPDATA%\NextEditor`, which stays. It ends 1 minute after the last window, but with the assistant on it goes on after the removal.
- **Proof of an upgrade with windows open.** The runner installs and removes, and does not install a newer version over an open editor.
