# Release

## Goal

A tag gives an installer (MSI) and a zip of the same build, tried on a clean computer before anybody downloads them.

## What the person gets

| File | What it is |
|------|------------|
| `NextEditor-<version>-windows-x64.msi` | Installs for the person, without the administrator |
| `NextEditor-<version>-windows-x64.zip` | The same files. The editor in it writes its shortcut, as the installed one does |
| `NextEditor-<version>-symbols.zip` | The `.pdb` files, only to read a crash report. The other two do not have them |
| `SHA256SUMS.txt` | The SHA-256 of the three |

The installer makes this:

| What | Where |
|------|-------|
| The editor | `%LOCALAPPDATA%\Programs\NextEditor\app\current\`, with the licenses |
| The updater | `app\nextupdate.exe`, outside of the folder that it changes ([update-and-reopen](update-and-reopen.md)) |
| The shortcut | `NextEditor.lnk` in the Start menu of the person. It has the name, program, folder and ID that the editor gives to its own, so the editor corrects that one and there is never a second |
| The entry in the installed apps | With the version and the icon |

- **A new version over an old one** closes the open windows, as Windows does at a shutdown: each writes its session first. Then it takes the old version out. The same version can be installed again, and an older one is refused.
- **Removing it** takes the whole `app\`, also what an update of the editor put there. Settings and sessions in `%APPDATA%\NextEditor` stay.
- **The version** is the one of `build.zig.zon`: in the programs (properties of the file in the Explorer), in a crash report, in the installer and in the names of the files.

## Without administrator rights

The package asks for none: its Word Count has [bit 3, "elevated privileges are not required"](https://learn.microsoft.com/en-us/windows/win32/msi/word-count-summary), it does not set `ALLUSERS`, and it writes only in the profile and in `HKEY_CURRENT_USER`.

The entry of the installed apps is in `HKEY_LOCAL_MACHINE` all the same. That is not because the runner is an administrator. The service of Windows Installer writes it, and [its documentation names only that place](https://learn.microsoft.com/en-us/windows/win32/msi/uninstall-registry-key). Seen on a computer with UAC on: all 12 programs installed for one person without elevation have it there, none in `HKEY_CURRENT_USER`. [Windows shows the entry only to the person who installed it](https://learn.microsoft.com/en-us/windows/win32/msi/installation-context).

The proof is the second account of the workflow, below.

## Reading a crash report

An installed editor has no names for its places. Its `crash.txt` says the version, and for each call the program and the distance from its start: `nexteditor + 0x2AC3B2`. To get the names, unpack the symbols of that version and run:

```powershell
python scripts/read_crash.py crash.txt <folder of the .pdb files>
```

It gives the same text with `next::CrashOnPurpose  (crash_report.cpp:153)`. The symbols of another build give wrong names without a warning, so take the zip of the same release. `crash.dmp` has the ID of the build in it, and a debugger refuses symbols that do not match.

## How to make it here

```powershell
zig build release -Dtarget=x86_64-windows-gnu
dotnet build tools/installer/NextEditor.wixproj -c Release
./tools/installer/pack.ps1 -Name NextEditor-0.1.0-windows-x64 -Version 0.1.0 -To zig-out/dist
```

The first line writes `zig-out/release` and `zig-out/release-symbols`, emptied before. Without the target, Zig builds for the processor of this computer, and the program can fail on others, so the step refuses. The second needs the .NET SDK, gets [WiX](../decisions/0008-wix-installer.md) from NuGet and writes `zig-out/installer`. The third puts the files of the release together, in a new folder.

## The workflow

`.github/workflows/release.yml` builds without a cache and makes the installer twice from the same files, once as version 0.0.1. Then `tools/installer/try_installer.ps1`, which refuses to run anywhere else, does this on the runner, first as its administrator and then as a new account without administrator rights:

1. installs 0.0.1, and compares every file with the build
2. opens the installed editor, hidden, with a text that is not saved, and installs the real version over it
3. looks that the window closed by itself, that the settings and the text are still there, and that every file is new
4. opens the new version, and tries the old one over it, which has to be refused
5. removes it, and looks that only the settings and sessions stayed

After each step there has to be one shortcut and one entry with the right version. A last step breaks an editor on purpose and reads its report with the symbols.

| Started by | Checks of the CI | Result |
|------------|------------------|--------|
| A tag `v<version>` | Have to pass first, for the commit of the tag | A **draft** of the release, with the text of `.github/release-notes.md`. Only a person publishes it |
| Hand | Not awaited | The files are the artifact of the run, for 14 days. Nothing is published |

The workflow builds with `-Dofficial=true`, which makes the programs look for newer releases. Leave it out here.

To make a version: raise it in `build.zig.zon`, the only place that has it, collect the changelog, start the workflow by hand and try the installer, push the tag, read the draft and publish it. A tag that is not `v` and three numbers, or not the version of `build.zig.zon`, fails in the first minute and says which one it has to be.

### Signature, off until there is a certificate

`tools/installer/sign.ps1` runs twice: on the programs before the installers are made, and on the installer before it is tried and packed. Without the secret `SIGN_LOGIN` it says "Not signed" and changes nothing.

To turn it on, in the settings of the repository on GitHub:

| Name | Kind | What it is |
|------|------|------------|
| `SIGN_LOGIN` | Secret | The login at the company that keeps the certificate. Only these two steps get it, and GitHub hides it in the log |
| `SIGN_COMMAND` | Variable, which everybody with access can read | What that company says to run, in PowerShell. It finds the files in `$files` and the login only in `$env:SIGN_LOGIN` |

There is no secret for a `.pfx` file, because since June 2023 the key of a new certificate that Windows trusts [has to stay in hardware](https://cabforum.org/working-groups/code-signing/requirements/), so each company has its own way to reach it. A command that writes the login in another form, such as base64, shows it: GitHub hides only the exact text.

What has a signature already, such as the files of Python, keeps it. The release fails when a signature is missing, has no time of a server, or is one that Windows does not trust. Then change the words about the signature in `README.md` and `.github/release-notes.md`.

## Not done yet

- **A certificate.** The owner decided to go without one for now. Windows can show ["Windows protected your PC"](https://learn.microsoft.com/windows/apps/package-and-deploy/smartscreen-reputation) for the downloaded installer, and the person chooses **More info**, then **Run anyway**. Smart App Control of Windows 11, where it is on, can block it without that choice.
- **An upgrade from one release to the next** ([update-and-reopen](update-and-reopen.md)) is tried here with a server and releases of a test. With GitHub and with the MSI it needs two published versions.
- **What the person turned on in the editor** stays in Windows after the removal: the menu of the Explorer and the command `next` (`--register`), the bridge of Chrome, and the start with Windows.
- **The host** ([nexthost](nexthost.md)) runs from a copy in `%APPDATA%\NextEditor`, which stays. It ends 1 minute after the last window, but with the assistant on it goes on after the removal.
- **An upgrade while Chrome uses its bridge**, or while Claude works in a window, is not tried.
