# 0008. WiX 5 makes the installer

**Status:** accepted, 2026-12-28

## Context

A person installs the editor with an MSI, for themselves only and without an administrator. The MSI is made on the runner of the release and on the computer of whoever works on it, from the same files as the zip.

## Decision

WiX 5.0.2, pinned in `tools/installer/NextEditor.wixproj`. NuGet gives it, and the .NET SDK runs it.

| | Seen on 2026-12-28 |
|---|---|
| License | [MS-RL](https://www.nuget.org/packages/WixToolset.Sdk/5.0.2). It is only a tool of the build |
| Fee | None. [The fee started with WiX 6](https://docs.firegiant.com/wix/osmf/faq/): from 10 dollars a month, for who earns money with what it makes and has 10,000 dollars or more of revenue in a year |
| Support | [WiX 3, 4 and 5 are out of community support](https://www.firegiant.com/blog/2025/2/6/wix-v3-and-wix-v4-are-no-longer-in-community-support/) |

## Reasons

- It writes everything that this installer needs in one file of 50 lines: an installation for one person, the replacement of the old version, the shortcut with its ID, and the removal of a whole folder.
- Pinned, the same source gives the same installer, and no later version brings a fee by surprise.

## Cost

A flaw found in WiX 5 is corrected only for who pays. The way out is WiX 6 or later with its fee, which reads the same source, or another tool.
