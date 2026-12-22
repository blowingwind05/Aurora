#Requires -Version 7.3
param([string] $Compiler = 'ISCC.exe')
$ErrorActionPreference = 'Stop'
$desktop = Split-Path $PSScriptRoot
$work = (New-Item -ItemType Directory -Path "$desktop/obj/patch-$([guid]::NewGuid().ToString('N').Substring(0,8))").FullName
$base = "$work/base"
$target = "$work/target"
$env:TEMP = $env:TMP = $work
function Write-Fixture($root, $version, $system = 'a') {
    [ordered]@{version=$version; system=($system * 64)} | ConvertTo-Json | Set-Content "$root/AuroraWindows.json"
    & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $root | Out-Null
}
function New-Delta {
    & "$PSScriptRoot/New-WindowsPatch.ps1" -Base $base -Target $target -Work $work
}
foreach ($root in $base, $target) {
    foreach ($dir in 'Components/Host','Components/ViGEmBus','Components/VirtualDisplay','ui') {
        $null = New-Item -ItemType Directory -Path "$root/$dir" -Force
    }
    'driver' | Set-Content "$root/Components/VirtualDisplay/MttVDD.inf","$root/Components/VirtualDisplay/MttVDD.cat","$root/Components/VirtualDisplay/MttVDD.dll"
    'same' | Set-Content "$root/Components/Host/AuroraHostService.exe","$root/Components/ViGEmBus/ViGEmBus_1.22.0_x64_x86_arm64.exe","$root/ui/same.qml","$root/Components/Host/portable-host-setup","$root/Install Virtual Display.exe"
}
'old' | Set-Content "$base/Aurora.exe","$base/ui/obsolete.qml"
'new' | Set-Content "$target/Aurora.exe","$target/ui/added.qml"
Write-Fixture $base '1.0.0'
Write-Fixture $target '1.0.1' 'b'
if (New-Delta) { throw 'Overlay change accepted' }
foreach ($file in 'Components/Host/AuroraHostService.exe','Components/VirtualDisplay/MttVDD.dll','Install Virtual Display.exe') {
    'different' | Set-Content "$target/$file"
    Write-Fixture $target '1.0.1'
    if (New-Delta) { throw "System change accepted: $file" }
    Copy-Item "$base/$file" "$target/$file"
}
Write-Fixture $target '1.0.0'
try { New-Delta; throw 'Equal versions accepted' } catch { if ($_ -notmatch 'must be newer') { throw } }
Write-Fixture $target '1.0.1'
if ((New-Delta) -ne '1.0.0') { throw 'Missing patch' }
$entries = Get-Content "$work/AuroraDelta.iss" -Raw
$manifest = Get-Content "$work/AuroraBase.txt" -Raw
if ($entries -match 'same.qml|obsolete|Host|ViGEm' -or $entries -notmatch 'added.qml' -or
    $entries -notmatch 'Aurora.exe' -or $manifest -match 'portable-host-setup' -or
    $manifest -notmatch 'same.qml' -or $manifest -notmatch '-{64}\|ui\\added.qml' -or
    (Get-Content "$work/AuroraRemoved.iss" -Raw) -notmatch 'obsolete.qml') { throw 'Invalid delta' }

"  Result := '';" | Set-Content "$work/stub.iss"
$defines = @("/O$work","/DAuroraSourceDir=$target","/DAuroraIcon=$desktop/Assets/Aurora.ico",
    '/DAuroraVirtualDisplay=1',"/DAuroraHostServicePayload=$target/Aurora.exe",
    '/DAuroraVersion=1.0.1',"/DAuroraPrivacyOverlay=$work/stub.iss",'/DAuroraPrivacyOverlaySha256=0',
    "/DAuroraPrivacyCommandInclude=$work/stub.iss","/DAuroraHostServiceCommandInclude=$work/stub.iss")
foreach ($kind in 'Setup','Patch') {
    if ($kind -eq 'Patch') { $defines += @('/DAuroraPatchFrom=1.0.0',"/DAuroraPatchDir=$work") }
    & $Compiler /Q @defines "$PSScriptRoot/AuroraSetup.iss"
    if ($LASTEXITCODE) { throw "$kind compilation failed in $work" }
}
Get-Item "$work/Aurora-1.0.1-Setup.exe","$work/Aurora-1.0.0-to-1.0.1-Patch.exe"
# Run only a lowest-privilege, registry-free fixture. Stub the machine
# registration and ACL calls, retaining the real manifest and Inno file logic.
$fixture = "$work\isolated"
Copy-Item -LiteralPath $base -Destination $fixture -Recurse
$null = New-Item -ItemType Directory -Path "$fixture/Installer"
'fixture' | Set-Content "$fixture/Installer/unins000.exe","$fixture/Installer/unins000.dat","$fixture/user.txt"
$source = Get-Content "$PSScriptRoot/AuroraSetup.iss" -Raw
$source = $source.Replace('PrivilegesRequired=admin','PrivilegesRequired=lowest').
    Replace('UsePreviousAppDir=yes','UsePreviousAppDir=no').
    Replace('CreateUninstallRegKey=PatchAccepted','CreateUninstallRegKey=no').
    Replace('UninstallFilesDir={app}\Installer','UninstallFilesDir={app}\FixtureLog').
    Replace('DefaultDirName={autopf}\Aurora',"DefaultDirName=$work\unused").
    Replace('AppId={{2EBC707A-8C2F-45C4-9F9C-BAD150CB483B}',"AppId=Fixture-$([guid]::NewGuid())").
    Replace('SetupLogging=yes','SetupLogging=no')
if ($source -match 'PrivilegesRequired=admin|CreateUninstallRegKey=PatchAccepted|UsePreviousAppDir=yes' -or
    $source -notmatch 'AppId=Fixture-') { throw 'Isolation checks failed' }
$source | Set-Content "$work/fixture.iss"
Copy-Item "$PSScriptRoot/PrivacyOverlaySetup.issinc" $work
$code = Get-Content "$PSScriptRoot/WindowsPatch.issinc" -Raw
$code = $code -replace '(?s)if not RegQueryStringValue.*?not PlainPath\(Uninstaller\)', "if (CompareText(Root, '$fixture\') <> 0) or not PlainPath(Uninstaller)"
$code.Replace("  RememberUninstaller;","").Replace("RunPrivacyProvisioning('Prepare', '')","True") |
    Set-Content "$work/WindowsPatch.issinc"
& $Compiler /Q @defines /Fisolated "$work/fixture.iss"
if ($LASTEXITCODE) { throw "Fixture compilation failed in $work" }
function Invoke-Fixture([int] $Expected, [string] $Location = $fixture) {
    $argsList = @('/VERYSILENT','/NORESTART','/SUPPRESSMSGBOXES','/NOCLOSEAPPLICATIONS','/NORESTARTAPPLICATIONS',
        "/DIR=$Location","/LOG=$work/run.log")
    & "$work/isolated.exe" @argsList | Out-Null
    if ($LASTEXITCODE -ne $Expected) { throw "Expected $Expected, got $LASTEXITCODE in $work/run.log" }
    if ($Expected -eq 42 -and ((Get-Content "$fixture/Aurora.exe") -ne 'old' -or
        (Test-Path "$fixture/FixtureLog") -or !(Test-Path "$fixture/ui/obsolete.qml"))) { throw 'Mismatch modified files' }
}
Invoke-Fixture 42
Remove-Item -LiteralPath "$fixture/Components/Host/portable-host-setup"
Invoke-Fixture 42 "$work\other"
if (Test-Path "$work/other") { throw 'Created a rejected directory' }
Move-Item -LiteralPath "$fixture/Installer/unins000.exe" -Destination "$fixture/Installer/saved.exe"
Invoke-Fixture 42
Move-Item -LiteralPath "$fixture/Installer/saved.exe" -Destination "$fixture/Installer/unins000.exe"
'local' | Set-Content "$fixture/ui/added.qml"
Invoke-Fixture 42
Remove-Item -LiteralPath "$fixture/ui/added.qml"
'changed' | Set-Content "$fixture/ui/same.qml"
Invoke-Fixture 42
Copy-Item "$base/ui/same.qml" "$fixture/ui/same.qml"
Invoke-Fixture 0
if (!(Test-Path "$fixture/FixtureLog/unins000.dat") -or (Get-Content "$fixture/Aurora.exe") -ne 'new' -or !(Test-Path "$fixture/ui/added.qml") -or
    (Test-Path "$fixture/ui/obsolete.qml") -or (Get-Content "$fixture/user.txt") -ne 'fixture') {
    throw "Incorrect resulting files in $fixture"
}
'corrupt' | Set-Content "$base/Aurora.exe"
try { New-Delta; throw 'Corrupt base accepted' } catch { if ($_ -notmatch 'manifest mismatch') { throw } }
