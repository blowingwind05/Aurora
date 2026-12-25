#Requires -Version 7.3
param([string] $Compiler = 'ISCC.exe', [string] $WorkParent = "$PSScriptRoot/../obj")
$ErrorActionPreference = 'Stop'
$desktop = Split-Path $PSScriptRoot
$work = (New-Item -ItemType Directory -Path "$WorkParent/patch-$([guid]::NewGuid().ToString('N').Substring(0,8))").FullName
$base = "$work/base"
$target = "$work/target"
$env:TEMP = $env:TMP = $work
function Write-Fixture($root, $version, $system = 'a', $hostHash = 'c', $privacyHash = 'd', [switch] $Legacy) {
    $stamp = [ordered]@{version=$version; system=($system * 64)}
    if (!$Legacy) {
        $stamp.host = $hostHash * 64
        $stamp.privacy = $privacyHash * 64
    }
    $stamp | ConvertTo-Json | Set-Content "$root/AuroraWindows.json"
    & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $root | Out-Null
}
function New-Delta {
    & "$PSScriptRoot/New-WindowsPatch.ps1" -Base $base -Target $target -Work $work
}
function Assert-Delta([string[]] $Expected = @(), [string] $ChangedFile) {
    $include = "$work/AuroraPatchComponents.iss"
    if (Test-Path -LiteralPath $include) { Remove-Item -LiteralPath $include }
    $from = @(New-Delta)
    if ($from.Count -ne 1 -or $from[0] -cne '1.0.0') { throw "Unexpected patch result: $from" }
    $actual = foreach ($line in Get-Content -LiteralPath $include) {
        if ($line -cmatch '^\s*#define\s+AuroraPatch(\w+)\b') { $Matches[1] }
    }
    if ((($actual | Sort-Object) -join ',') -cne (($Expected | Sort-Object) -join ',')) {
        throw "Expected components [$Expected], got [$actual] for $ChangedFile"
    }
    if ($ChangedFile -and !(Select-String -LiteralPath "$work/AuroraDelta.iss" -SimpleMatch $ChangedFile.Replace('/', '\') -Quiet)) {
        throw "Missing replacement for $ChangedFile"
    }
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
Write-Fixture $base '1.0.0' -Legacy
Write-Fixture $target '1.0.1'
Assert-Delta
Write-Fixture $target '1.0.1' 'b'
Assert-Delta Host,Privacy

Write-Fixture $base '1.0.0'
Assert-Delta
Write-Fixture $target '1.0.1' 'b' -hostHash 'e'
Assert-Delta Host
Write-Fixture $target '1.0.1' 'b' -privacyHash 'f'
Assert-Delta Privacy

$gamepad = 'Components/ViGEmBus/ViGEmBus_1.22.0_x64_x86_arm64.exe'
$changes = [ordered]@{
    'Components/Host/AuroraHostService.exe' = 'Host'
    'Components/VirtualDisplay/MttVDD.dll' = 'Display'
    'Install Virtual Display.exe' = 'Display'
    $gamepad = 'Gamepad'
}
foreach ($file in $changes.Keys) {
    'different' | Set-Content "$target/$file"
    Write-Fixture $target '1.0.1'
    Assert-Delta $changes[$file] $file
    Copy-Item "$base/$file" "$target/$file"
}
# The portable wrapper is versioned separately from the deployed service.
$wrapper = 'Components/Host/AuroraHostServiceProvisioner.exe'
'wrapper' | Set-Content "$target/$wrapper"
Write-Fixture $target '1.0.1'
Assert-Delta -ChangedFile $wrapper
Remove-Item -LiteralPath "$target/$wrapper"
foreach ($file in 'Remove Virtual Display.exe','Components/VirtualDisplay/LICENSE.txt','Components/ViGEmBus/LICENSE.txt','Components/Host/licenses.txt') {
    'metadata' | Set-Content "$target/$file"
    Write-Fixture $target '1.0.1'
    Assert-Delta -ChangedFile $file
    Remove-Item -LiteralPath "$target/$file"
}
Write-Fixture $target '1.0.0'
try { New-Delta; throw 'Equal versions accepted' } catch { if ($_ -notmatch 'must be newer') { throw } }
Write-Fixture $target '1.0.1'
Assert-Delta
$entries = Get-Content "$work/AuroraDelta.iss" -Raw
$manifest = Get-Content "$work/AuroraBase.txt" -Raw
if ($entries -match 'same.qml|obsolete|Host|ViGEm' -or $entries -notmatch 'added.qml' -or
    $entries -notmatch 'Aurora.exe' -or $manifest -match 'portable-host-setup' -or
    $manifest -notmatch 'same.qml' -or $manifest -notmatch '-{64}\|ui\\added.qml' -or
    (Get-Content "$work/AuroraRemoved.iss" -Raw) -notmatch 'obsolete.qml') { throw 'Invalid delta' }

"  Result := '';" | Set-Content "$work/stub.iss"
'host' | Set-Content "$work/AuroraHostServicePayload.zip"
'privacy' | Set-Content "$work/AuroraPrivacyOverlay.exe"
$privacySha = (Get-FileHash "$work/AuroraPrivacyOverlay.exe").Hash
$defines = @("/O$work","/DAuroraSourceDir=$target","/DAuroraIcon=$desktop/Assets/Aurora.ico",
    '/DAuroraVirtualDisplay=1',"/DAuroraHostServicePayload=$work/AuroraHostServicePayload.zip",
    '/DAuroraVersion=1.0.1',"/DAuroraPrivacyOverlay=$work/AuroraPrivacyOverlay.exe","/DAuroraPrivacyOverlaySha256=$privacySha",
    "/DAuroraPrivacyCommandInclude=$work/stub.iss","/DAuroraHostServiceCommandInclude=$work/stub.iss")
foreach ($kind in 'Setup','Patch') {
    if ($kind -eq 'Patch') { $defines += @('/DAuroraPatchFrom=1.0.0',"/DAuroraPatchDir=$work") }
    & $Compiler /Q @defines "$PSScriptRoot/AuroraSetup.iss"
    if ($LASTEXITCODE) { throw "$kind compilation failed in $work" }
}
Get-Item "$work/Aurora-1.0.1-Setup.exe","$work/Aurora-1.0.0-to-1.0.1-Patch.exe"
# Run only a lowest-privilege, registry-free fixture. Keep the real dispatch,
# payload extraction and manifest checks, but intercept external processes.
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
$stubs = @'
function FixtureProvision(Component, Mode: String; var Code: Integer): Boolean;
begin
  Log('FixtureCall=' + Component + '.' + Mode);
  Code := 0;
  Result := True;
end;

function FixtureExec(FileName, Params, WorkingDir: String; ShowCmd: Integer;
  Wait: TExecWait; var Code: Integer): Boolean;
begin
  Code := 0;
  Result := True;
  if Params = 'query ViGEmBus' then
    Log('FixtureCall=Gamepad.Query')  { already installed }
  else if (ExtractFileName(FileName) = 'Install Virtual Display.exe') and (Params = '/setup-silent') then
    Log('FixtureCall=Display.Install')
  else
  begin
    Log('FixtureCall=Unexpected ' + FileName + ' ' + Params);
    Result := False;
  end;
end;
'@
$provision = '(?s)\bExecAndLogOutput\(.*?ewWaitUntilTerminated, Code, nil\)'
$source = $source -replace $provision, "FixtureProvision('Host', Mode, Code)"
$source = $source -replace '\bExec\(', 'FixtureExec('
$source = $source -creplace '(?m)^\[Code\](?=\r?$)', "[Code]`n$stubs`n"
$privacy = (Get-Content "$PSScriptRoot/PrivacyOverlaySetup.issinc" -Raw) -replace $provision, "FixtureProvision('Privacy', Mode, Code)"
$patch = (Get-Content "$PSScriptRoot/WindowsPatch.issinc" -Raw).Replace('  RememberUninstaller;', '')
# Only the embedded, pinned Zstd decoder runs in the isolated fixture.
if (($source + $privacy + $patch.Replace('Exec(Decoder,', 'Decode(')) -match '\bExec(AndLogOutput)?\s*\(' -or
    $source -notmatch "FixtureProvision\('Host'" -or $privacy -notmatch "FixtureProvision\('Privacy'") {
    throw 'External process stubs incomplete'
}
$source | Set-Content "$work/fixture.iss"
$privacy | Set-Content "$work/PrivacyOverlaySetup.issinc"
function New-IsolatedPatch {
    Copy-Item -LiteralPath $base -Destination $fixture -Recurse
    $null = New-Item -ItemType Directory -Path "$fixture/Installer"
    'fixture' | Set-Content "$fixture/Installer/unins000.exe","$fixture/Installer/unins000.dat","$fixture/user.txt"
    $code = $patch -replace '(?s)if not RegQueryStringValue.*?not PlainPath\(Uninstaller\)', "if (CompareText(Root, '$fixture\') <> 0) or not PlainPath(Uninstaller)"
    if ($code -eq $patch) { throw 'Registration stub missing' }
    $code | Set-Content "$work/WindowsPatch.issinc"
    & $Compiler /Q @defines /Fisolated "$work/fixture.iss"
    if ($LASTEXITCODE) { throw "Fixture compilation failed in $work" }
}
function Invoke-Fixture([int] $Expected, [string] $Location = $fixture, [string[]] $Calls = @()) {
    $argsList = @('/VERYSILENT','/NORESTART','/SUPPRESSMSGBOXES','/NOCLOSEAPPLICATIONS','/NORESTARTAPPLICATIONS',
        "/DIR=$Location","/LOG=$work/run.log")
    $timer = [Diagnostics.Stopwatch]::StartNew()
    & "$work/isolated.exe" @argsList | Out-Null
    Write-Host "Fixture $Expected $($timer.ElapsedMilliseconds) ms"
    if ($LASTEXITCODE -ne $Expected) { throw "Expected $Expected, got $LASTEXITCODE in $work/run.log" }
    $observed = foreach ($line in Get-Content "$work/run.log") {
        if ($line -match 'FixtureCall=(.+)$') { $Matches[1] }
    }
    if ((($observed | Sort-Object) -join ',') -cne (($Calls | Sort-Object) -join ',')) {
        throw "Expected [$Calls], got [$observed] in $work/run.log"
    }
    if ($Expected -eq 42 -and ((Get-Content "$fixture/Aurora.exe") -ne 'old' -or
        (Test-Path "$fixture/FixtureLog") -or !(Test-Path "$fixture/ui/obsolete.qml"))) { throw 'Mismatch modified files' }
}
$fixture = "$work\plain"
New-IsolatedPatch
Remove-Item -LiteralPath "$fixture/Components/Host/portable-host-setup"
Invoke-Fixture 0 -Calls 'Privacy.Prepare'
if ((Get-Content "$fixture/Aurora.exe") -ne 'new') { throw 'Plain patch was not applied' }

foreach ($file in $changes.Keys) { 'different' | Set-Content "$target/$file" }
Write-Fixture $target '1.0.1' 'b' 'e' 'f'
$bytes = [byte[]]::new(256KB)
[Random]::new(83).NextBytes($bytes)
[IO.File]::WriteAllBytes("$base/ui/binary file.bin", $bytes)
$bytes[4096] = $bytes[4096] -bxor 255
[IO.File]::WriteAllBytes("$target/ui/binary file.bin", $bytes)
Copy-Item "$target/ui/binary file.bin" "$target/ui/duplicate.bin"
& "$PSScriptRoot/Artifact-Checksums.ps1" -Path $base | Out-Null
& "$PSScriptRoot/Artifact-Checksums.ps1" -Path $target | Out-Null
Assert-Delta Host,Privacy,Display,Gamepad
if ((Get-Content "$work/AuroraRestore.iss" -Raw) -notmatch 'binary file.bin') { throw 'Zstd delta not selected' }
if (@(Select-String -LiteralPath "$work/AuroraDelta.iss" -SimpleMatch '{tmp}\delta0.bin').Count -ne 2) {
    throw 'Identical targets must share the restored file'
}
$fixture = "$work\isolated"
$restore = Get-Content "$work/AuroraRestore.iss" -Raw
($restore -replace "(RestoreDelta\(.*?, 'delta0', ')[A-F0-9]{64}", ('$1' + ('F' * 64))) | Set-Content "$work/AuroraRestore.iss"
New-IsolatedPatch
Remove-Item -LiteralPath "$fixture/Components/Host/portable-host-setup"
Invoke-Fixture 42 -Calls 'Privacy.Prepare'
if (!(Select-String -LiteralPath "$work/run.log" -SimpleMatch 'Could not restore and verify' -Quiet)) {
    throw 'Corrupt reconstruction did not trigger full Setup fallback'
}
$restore | Set-Content "$work/AuroraRestore.iss"
$fixture = "$work\accepted"
New-IsolatedPatch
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
Invoke-Fixture 0 -Calls 'Privacy.Prepare','Privacy.Install','Host.Verify','Host.Install','Display.Install','Gamepad.Query'
if ((Get-FileHash "$fixture/ui/binary file.bin").Hash -ne (Get-FileHash "$target/ui/binary file.bin").Hash) { throw 'Restored file mismatch' }
if ((Get-FileHash "$fixture/ui/duplicate.bin").Hash -ne (Get-FileHash "$target/ui/duplicate.bin").Hash) { throw 'Duplicate file mismatch' }
foreach ($file in $changes.Keys) {
    if ((Get-Content "$fixture/$file") -ne 'different') { throw "Component not updated: $file" }
}
if (!(Test-Path "$fixture/FixtureLog/unins000.dat") -or (Get-Content "$fixture/Aurora.exe") -ne 'new' -or !(Test-Path "$fixture/ui/added.qml") -or
    (Test-Path "$fixture/ui/obsolete.qml") -or (Get-Content "$fixture/user.txt") -ne 'fixture') {
    throw "Incorrect resulting files in $fixture"
}
'corrupt' | Set-Content "$base/Aurora.exe"
try { New-Delta; throw 'Corrupt base accepted' } catch { if ($_ -notmatch 'manifest mismatch') { throw } }
