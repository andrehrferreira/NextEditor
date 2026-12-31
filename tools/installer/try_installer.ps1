<#
Installs NextEditor over an older version, opens it, removes it, and looks at what is there after each step. First as the account that
starts it, then as a new one without administrator rights. Only for the runner of the release: it changes the computer.

    ./tools/installer/try_installer.ps1 -New <msi> -Old <msi of a lower version> -Files zig-out/release -Version 0.1.0 -OldVersion 0.0.1

-Report is for the second account, which gets this script with it and writes there what it saw.
#>
param(
    [Parameter(Mandatory)] [string] $New,
    [Parameter(Mandatory)] [string] $Old,
    [Parameter(Mandatory)] [string] $Files,
    [Parameter(Mandatory)] [string] $Version,
    [Parameter(Mandatory)] [string] $OldVersion,
    [string] $Report
)
$ErrorActionPreference = 'Stop'
$person = 'nextperson'
$passed = 'Everything was as it should be'
if (-not $Report -and $env:GITHUB_ACTIONS -ne 'true') { throw 'Only for the runner of the release: it installs and removes NextEditor on this computer' }
if ($Report -and [Environment]::UserName -ne $person) { throw "Only for the account $person" }

# A program that starts as another account can have the variables and the usual folders of the first one: seen on the runner. So from its own profile.
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$profileFolder = [string](Get-ItemProperty "HKLM:\Software\Microsoft\Windows NT\CurrentVersion\ProfileList\$sid").ProfileImagePath
$local = "$profileFolder\AppData\Local"
$env:USERPROFILE = $profileFolder
$env:LOCALAPPDATA = $local
$env:APPDATA = "$profileFolder\AppData\Roaming"
$env:TEMP = $env:TMP = "$local\Temp"
$log = "$env:TEMP\msi.log"
$folder = "$local\Programs\NextEditor"
$program = "$folder\app\current\nexteditor.exe"
$menu = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs"
$store = "$env:APPDATA\NextEditor"
$work = "$env:TEMP\work"
$words = 'written and not saved'

function Invoke-Msi([string] $what, [string] $msi, [int] $expected = 0) {
    $ended = (Start-Process msiexec -ArgumentList $what, "`"$msi`"", '/qn', '/norestart', '/l*v', "`"$log`"" -Wait -PassThru).ExitCode
    if ($ended -ne $expected) { Get-Content $log -Tail 80; throw "msiexec $what $(Split-Path -Leaf $msi) ended with $ended and not with $expected" }
}

# Windows Installer writes it in HKLM, also for one person. Windows shows what is in any of the three.
function Get-Entry {
    foreach ($place in 'HKLM:\Software', 'HKLM:\Software\WOW6432Node', 'HKCU:\Software') {
        foreach ($key in Get-ChildItem "$place\Microsoft\Windows\CurrentVersion\Uninstall" -ErrorAction Ignore) {
            if ($key.GetValue('DisplayName') -eq 'NextEditor') { [pscustomobject]@{ Key = $key.Name; Version = $key.GetValue('DisplayVersion') } }
        }
    }
}

function Get-Shortcut { @(Get-ChildItem $menu -Recurse -Filter 'NextEditor*.lnk') }

function Assert-Installed([string] $wanted, [string] $when) {
    $entry = @(Get-Entry)
    if ($entry.Count -ne 1 -or $entry[0].Version -ne $wanted) { Get-Content $log -Tail 80; throw "$when the installed apps have $($entry.Count) entries, with the version $($entry.Version)" }
    $found = @(Get-Shortcut)
    if ($found.Count -ne 1) { throw "$when the Start menu has $($found.Count) shortcuts" }
    $link = (New-Object -ComObject WScript.Shell).CreateShortcut($found[0].FullName)
    if ($link.TargetPath -ne $program -or $link.WorkingDirectory.TrimEnd('\') -ne $folder) { throw "$when the shortcut leads to $($link.TargetPath) in $($link.WorkingDirectory)" }
    "${when}: version $wanted, one shortcut, one entry in $($entry[0].Key)"
}

function Assert-Files([string] $when) {
    $built = @(Get-ChildItem $Files -Recurse -File)
    foreach ($file in $built) {
        $installed = Join-Path $folder $file.FullName.Substring($Files.Length)
        if ((Get-FileHash $file.FullName).Hash -ne (Get-FileHash $installed).Hash) { throw "$when $installed is not the file of the build" }
    }
    $there = @(Get-ChildItem $folder -Recurse -File)
    if ($there.Count -ne $built.Count) { throw "$when there are $($there.Count) files, and the build has $($built.Count)" }
    "${when}: $($built.Count) files, each as in the build"
}

# The editor says that its window is ready, as it does to nextupdate.exe.
function Open-Editor([string[]] $more = @()) {
    $name = "NextEditorTrial$([guid]::NewGuid().ToString('N'))"
    $ready = [Threading.EventWaitHandle]::new($false, 'ManualReset', $name)
    $editor = Start-Process $program -ArgumentList (@("`"$work`"", '--hidden', '--start-menu', "`"$menu`"", '--settings', "`"$store`"", '--ready', $name) + $more) -PassThru
    $null = $editor.Handle # without it the exit code is lost
    if (-not $ready.WaitOne(60000)) { throw 'The installed editor did not open' }
    $editor
}

function Test-Installer {
    $me = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
    $isAdministrator = $me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    "The account $([Environment]::UserName), $($isAdministrator ? 'an administrator' : 'without administrator rights')"
    if ($Report -and $isAdministrator) { throw 'This account proves nothing' }

    New-Item -ItemType Directory -Force $env:TEMP, $store, $work | Out-Null
    Set-Content "$store\kept.txt" 'mine'
    Set-Content "$store\settings.json" '{"appearance.text-size": 15}'
    Set-Content "$work\notes.txt" 'saved'
    $settings = (Get-FileHash "$store\settings.json").Hash

    Invoke-Msi '/i' $Old
    Assert-Installed $OldVersion 'After the installation'
    Assert-Files 'After the installation'

    # What an update of the editor leaves and changes, and an open window with a text that is not saved.
    New-Item -ItemType File -Force "$folder\app\previous\left.txt" | Out-Null
    Set-Content "$folder\app\current\LICENSE" 'changed'
    $editor = Open-Editor '--step', '"open notes.txt"', '--step', '"wait 20"', '--step', "`"type $words`"", '--step', '"until \"nothing\""'
    Start-Sleep 5
    if ($editor.HasExited) { throw "The editor ended with $($editor.ExitCode) before the upgrade" }
    Invoke-Msi '/i' $New
    if (-not $editor.WaitForExit(10000)) { throw 'The window of the old version is still open' }
    Assert-Installed $Version 'After the upgrade'
    Assert-Files 'After the upgrade'
    $shown = (Get-Item $program).VersionInfo.ProductVersion
    if ($shown -ne $Version) { throw "The program says that its version is $shown" }
    if (-not (Select-String -Path "$store\reports\logs\*.log" -SimpleMatch 'Windows ends the session')) { throw 'The window was ended, and did not close by itself' }
    if ((Get-FileHash "$store\settings.json").Hash -ne $settings) { throw 'The settings are not as before' }
    if (-not (Get-ChildItem "$store\sessions" -Recurse -File | Select-String -SimpleMatch $words)) { throw 'The text that was not saved is gone' }
    'The upgrade closed the open window, and the settings and the session stayed'

    $editor = Open-Editor
    Start-Sleep 2
    $editor.Kill()
    $editor.WaitForExit()
    Assert-Installed $Version 'After the editor'

    Invoke-Msi '/i' $Old 1603
    Assert-Installed $Version 'After an older version, which is refused'

    # As the button Upgrade does it: the updater runs from a copy, closes the window, installs and opens the window again.
    Invoke-Msi '/x' $New
    Invoke-Msi '/i' $Old
    $keep = (New-Item -ItemType Directory -Force "$store\updates").FullName
    Copy-Item "$folder\app\nextupdate.exe" $keep
    $editor = Open-Editor
    $given = '--app', "`"$folder\app`"", '--msi', "`"$New`"", '--keep', "`"$keep\before`"", '--windows', "`"$store\windows`"", '--quiet', 'yes', '--with', '--hidden', '--with', '--settings', '--with', "`"$store`""
    $updater = Start-Process "$keep\nextupdate.exe" -ArgumentList $given -PassThru
    $null = $updater.Handle
    if (-not $updater.WaitForExit(180000)) { throw 'The updater did not end' }
    if ($updater.ExitCode) { throw "The updater ended with $($updater.ExitCode)" }
    if (-not $editor.HasExited) { throw 'The window of the old version is still open after the updater' }
    $again = @(Get-Process nexteditor -ErrorAction Ignore | Where-Object Path -eq $program)
    if ($again.Count -ne 1) { throw "$($again.Count) windows came back after the updater" }
    $again | Stop-Process -Force
    $again | Wait-Process -ErrorAction Ignore
    Assert-Installed $Version 'After the updater'
    Assert-Files 'After the updater'

    New-Item -ItemType File -Force "$folder\app\previous\left.txt" | Out-Null
    Invoke-Msi '/x' $New
    if (Test-Path $folder) { Get-ChildItem $folder -Recurse | Select-Object -First 20; throw 'The folder is still there' }
    if (@(Get-Shortcut).Count -or @(Get-Entry).Count) { throw 'The shortcut or the entry of the installed apps is still there' }
    foreach ($each in 'kept.txt', 'settings.json', 'sessions') { if (-not (Test-Path "$store\$each")) { throw "$each was removed" } }
    'After the removal: nothing of it, and the settings and the session stayed'
}

if ($Report) {
    # What this account prints does not reach the log of the run, so it goes through a file.
    try { Test-Installer *>&1 | Out-File -Append $Report; $passed | Out-File -Append $Report }
    catch { "FAILED: $_`n$($_.ScriptStackTrace)" | Out-File -Append $Report }
    return
}

$New, $Old, $Files = $New, $Old, $Files | ForEach-Object { (Resolve-Path $_).Path.TrimEnd('\') }
Test-Installer

# The Windows of GitHub is a server, and a server lets only administrators install what nobody assigned (error 1625, DisableMSI 1 when
# nothing is set). The Windows of a person allows it, so this one is set as that.
$policy = 'HKLM:\SOFTWARE\Policies\Microsoft\Windows\Installer'
if (-not (Test-Path $policy)) { New-Item $policy -Force | Out-Null }
New-ItemProperty $policy -Name DisableMSI -Value 0 -PropertyType DWord -Force | Out-Null

# A place that the new account can read, and where it writes what it saw.
$shared = "$env:PUBLIC\nexteditor-trial"
New-Item -ItemType Directory $shared | Out-Null
Copy-Item $New, $Old, $PSCommandPath $shared
Copy-Item $Files "$shared\release" -Recurse
icacls $shared /grant '*S-1-5-32-545:(OI)(CI)M' /T /Q | Out-Null
if ($LASTEXITCODE) { throw "icacls ended with $LASTEXITCODE" }
$password = ConvertTo-SecureString "Aa1!$([guid]::NewGuid())" -AsPlainText -Force
New-LocalUser $person -Password $password | Out-Null
Add-LocalGroupMember -SID S-1-5-32-545 -Member $person
$told = "$shared\report.txt"
$given = '-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', "`"$shared\$(Split-Path -Leaf $PSCommandPath)`"", '-New', "`"$shared\$(Split-Path -Leaf $New)`"",
    '-Old', "`"$shared\$(Split-Path -Leaf $Old)`"", '-Files', "`"$shared\release`"", '-Version', $Version, '-OldVersion', $OldVersion, '-Report', "`"$told`""
Start-Process "$PSHOME\pwsh.exe" -ArgumentList $given -Credential ([pscredential]::new($person, $password)) -LoadUserProfile -WorkingDirectory $shared
$seen = ''
for ($i = 0; $i -lt 300 -and $seen -notmatch "(?m)^($passed|FAILED: )"; $i++) {
    Start-Sleep 1
    $seen = [string](Get-Content $told -Raw -ErrorAction Ignore)
}
$seen
if ($seen -notmatch "(?m)^$passed") { throw 'The installer did not work for an account without administrator rights' }
