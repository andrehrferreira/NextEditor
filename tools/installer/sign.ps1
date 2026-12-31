<#
Signs what is not signed yet, and looks that Windows takes each signature. Without a login it changes nothing, and says so.

    ./tools/installer/sign.ps1 zig-out/release

SIGN_LOGIN is the login at the company that keeps the certificate. SIGN_COMMAND is what that company says to run, in PowerShell: it finds the
files in $files, and the login only in $env:SIGN_LOGIN. docs/specs/release.md says why there is no file with the certificate.
#>
param([Parameter(Mandatory)] [string] $Path)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if (-not $env:SIGN_LOGIN) { Write-Output "Not signed, because there is no SIGN_LOGIN: $Path"; return }
if (-not $env:SIGN_COMMAND) { throw 'There is a SIGN_LOGIN and no SIGN_COMMAND' }
if ($env:SIGN_COMMAND.Contains($env:SIGN_LOGIN)) { throw 'SIGN_COMMAND has the login in it, and everybody can read that one. It has to say $env:SIGN_LOGIN' }

# Those of Python have the signature of Python already.
$files = @(Get-ChildItem $Path -Recurse -File -Include *.exe, *.dll, *.pyd, *.msi | Where-Object { (Get-AuthenticodeSignature $_).Status -eq 'NotSigned' } | ForEach-Object FullName)
if (-not $files) { throw "Nothing to sign in $Path" }
& ([scriptblock]::Create($env:SIGN_COMMAND))
foreach ($signature in $files | ForEach-Object { Get-AuthenticodeSignature -LiteralPath $_ }) {
    if ($signature.Status -ne 'Valid') { throw "$($signature.Path): $($signature.Status), $($signature.StatusMessage)" }
    # Without the time of a server, the signature ends with the certificate.
    if (-not $signature.TimeStamperCertificate) { throw "$($signature.Path): the signature has no time" }
}
Write-Output "Signed: $($files.Count) files in $Path"
