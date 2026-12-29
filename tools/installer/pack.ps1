<#
Puts what a release gives into one folder: the installer, a zip of the same files, a zip of the .pdb files, and their SHA-256.

    ./tools/installer/pack.ps1 -Name NextEditor-0.1.0-windows-x64 -Version 0.1.0
#>
param([Parameter(Mandatory)] [string] $Name, [Parameter(Mandatory)] [string] $Version, [string] $Built = 'zig-out', [string] $To = 'dist')
$ErrorActionPreference = 'Stop'
$Built = (Resolve-Path $Built).Path
$To = (New-Item -ItemType Directory $To).FullName
Copy-Item "$Built\installer\$Name.msi" $To
[IO.Compression.ZipFile]::CreateFromDirectory("$Built\release", "$To\$Name.zip", 'Optimal', $false)
[IO.Compression.ZipFile]::CreateFromDirectory("$Built\release-symbols", "$To\NextEditor-$Version-symbols.zip", 'Optimal', $false)
# As sha256sum writes it, so that sha256sum -c reads it.
$sums = Get-ChildItem $To | ForEach-Object { "$((Get-FileHash $_).Hash.ToLower())  $($_.Name)`n" }
[IO.File]::WriteAllText("$To\SHA256SUMS.txt", -join $sums)
Get-Content "$To\SHA256SUMS.txt"
