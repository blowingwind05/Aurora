# SPDX-License-Identifier: GPL-3.0-only
# Windows PowerShell 5.1. Exercise production migration with a fake SCM, no service or driver changes.
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$packaging = Split-Path -Parent $PSScriptRoot
function Read-Functions($Name, $Names) {
    $errors = $null
    $tree = [Management.Automation.Language.Parser]::ParseFile(
        (Join-Path $packaging $Name), [ref]$null, [ref]$errors)
    if ($errors) { throw $errors[0] }
    foreach ($fn in $tree.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]}, $false)) {
        if ($fn.Name -in $Names) { $fn.Extent.Text }
    }
}
$hostFunctions = Read-Functions 'Install-HostService.ps1' @('Get-AppLayout','Get-RegisteredLayout',
    'Get-PlainDirectory','Copy-ProfileTree','Install-HostService','Remove-Layout','Read-ProfileOwner')
. ([scriptblock]::Create($hostFunctions -join [Environment]::NewLine))
$privacyFunctions = Read-Functions 'Install-PrivacyOverlay.ps1' @('Prepare-Uninstaller','Get-PlainPath','Get-FileDigest')
. ([scriptblock]::Create($privacyFunctions -join [Environment]::NewLine))

$work = [IO.Path]::GetFullPath((Join-Path $packaging '..\obj\layout-tests'))
$test = [IO.Path]::Combine($work,[Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($test)
function Check-Target([string] $path) {
    $full = [IO.Path]::GetFullPath($path)
    if (!$full.StartsWith($test + '\',[StringComparison]::OrdinalIgnoreCase)) { throw $path }
}
function Assert-Layout($layout) { Check-Target $layout.Bin }
function Assert-PrivateTree([string]$path,[string]$Reader) { Check-Target $path }
function Assert-ProtectedPath($path,$type) { Check-Target $path }
function Set-ProtectedFile($path,$sddl) { Check-Target $path }
function Protect-InstallationDirectory($path) { Check-Target $path; [void][IO.Directory]::CreateDirectory($path) }
function Set-StageOwners($path) { Check-Target $path }
function Remove-PrivateTree($path,$reader) {
    Check-Target $path
    if (Test-Path -LiteralPath $path) { Remove-Item -LiteralPath $path -Recurse -Force }
}
function New-PrivateStage($path) {
    Check-Target $path
    return [IO.Directory]::CreateDirectory("$path.stage").FullName
}
function New-InstallationDirectory($path,$fresh) {
    if ($fresh) { throw 'Upgrade unexpectedly treated as a clean install' }
    return New-PrivateStage $path
}
function Expand-ServicePayload($path) { Check-Target $path; [IO.File]::WriteAllText("$path\AuroraHost.exe",'fixture') }
function Test-HostRunning { return !$script:stopped }
function Stop-HostService { $script:stopped = $true }
function Resume-HostService { $script:stopped = $false }
function Invoke-Sc($command,$options) {
    if ($command -eq 'sdshow') { return 'D:(A;;GA;;;BA)' }
    if ($command -eq 'create' -or $command -eq 'delete') { throw 'Unexpected service replacement' }
    if ($command -eq 'config' -and $options -like 'binPath=*') {
        if (!$script:stopped) { throw 'Service must be stopped' }
        $script:assigned = $options
    }
    if ($command -eq 'config' -and $options -eq 'start= demand' -and $script:fail) {
        $script:fail = $false
        throw 'Simulated SCM failure'
    }
}
$service = 'AuroraHostService'
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$legacyImage = "$test\Old host"
$legacyProfile = "$test\Old data"
$legacyControl = "$test\Old control"
# Use the same nested script-block boundary as the installed Inno bootstrap.
$reader = Read-Functions 'Install-HostService.ps1' @('Get-ServiceRegistration')
$reader = $reader.Replace('[Microsoft.Win32.Registry]::LocalMachine.OpenSubKey($serviceKey)', '$fixtureKey')
$fixtureKey = [pscustomobject]@{ ImagePath = '"'+$legacyImage+'\AuroraHostService.exe"'; Start=3; Type=16; ObjectName='LocalSystem' }
$fixtureKey | Add-Member ScriptMethod GetValue { param($name) $this.$name }
$fixtureKey | Add-Member ScriptMethod Dispose {}
$read = [scriptblock]::Create($reader + [Environment]::NewLine + 'Get-ServiceRegistration')
$registration = & $read
$registeredImage = $registration.Image
if ($registration.Startup -ne 'demand' -or $registeredImage -ne "$legacyImage\$service.exe") {
    throw 'Embedded Setup lost the legacy image path'
}
$fixtureKey.ImagePath = '"D:\Custom drive\Aurora\Service\Bin\AuroraHostService.exe"'
$fixtureKey.Start = 4
$next = & $read
if ($next.Startup -ne 'disabled' -or (Get-RegisteredLayout $next.Image).Root -ne 'D:\Custom drive\Aurora\Service') {
    throw 'Embedded Setup lost the relocated image path'
}
$old = Get-RegisteredLayout $registeredImage
$moving = $true
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$sid = $identity.User.Value
$identity.Dispose()
$app = "$test\Custom drive\Aurora"
$target = Get-AppLayout $app
$imageRoot = $target.Bin
$profile = $target.Profile
$controlRoot = $target.Control
$ownerFile = "$profile\owner.sid"
$image = "$imageRoot\$service.exe"
$previousImage = "$imageRoot.previous"
$previousEnv = $env:AURORA_PREVIOUS_UNINSTALLER
$previousApp = $env:AURORA_PRIVACY_SETUP_APP
try {
    if ((Get-RegisteredLayout $image).Control -ne $controlRoot) { throw 'Service path roundtrip failed' }
    foreach ($bad in @('C:\bad\..\path','relative','\\server\share','D:\bad%path')) {
        $rejected = $false
        try { $null = Get-AppLayout $bad } catch { $rejected = $true }
        if (!$rejected) { throw "Accepted unexpected path $bad" }
    }
    foreach ($path in @($old.Bin,$old.Control,"$legacyProfile\credentials",$target.Root)) {
        [void][IO.Directory]::CreateDirectory($path)
    }
    [IO.File]::WriteAllText($target.Marker,'AuroraHostService')
    [IO.File]::WriteAllText("$legacyProfile\owner.sid",$sid)
    [IO.File]::WriteAllText("$legacyProfile\sunshine_state.json",'paired')
    [IO.File]::WriteAllText("$legacyProfile\credentials\fixture",'private')
    [IO.File]::WriteAllText("$app\keep.txt",'unrelated')
    $script:stopped = $false
    $script:fail = $true
    try { Install-HostService $sid 'demand' $sid; throw 'Rollback not exercised' }
    catch { if ($_.Exception.Message -notmatch 'Simulated SCM failure') { throw } }
    if ($stopped -or !$assigned.Contains($registeredImage) -or [IO.Directory]::Exists($profile) -or
        ![IO.File]::Exists("$legacyProfile\owner.sid")) { throw 'Rollback lost the existing service' }
    Install-HostService $sid 'demand' $sid
    if ($stopped -or !$assigned.Contains($image) -or (Read-ProfileOwner) -ne $sid -or
        [IO.File]::ReadAllText("$profile\sunshine_state.json") -ne 'paired' -or
        [IO.File]::ReadAllText("$profile\credentials\fixture") -ne 'private') { throw 'Lost migrated profile' }
    Remove-Layout $old $sid
    $moving = $false
    $script:stopped = $true
    Install-HostService $sid 'demand' $sid
    if (!$stopped -or (Read-ProfileOwner) -ne $sid) { throw 'In-place update lost profile' }
    Remove-Layout $target $sid
    if ([IO.Directory]::Exists($legacyProfile) -or [IO.Directory]::Exists($target.Root) -or
        ![IO.File]::Exists("$app\keep.txt")) { throw 'Unexpected uninstall result' }

    $scope = 'Application'
    $publicAcl = 'fixture'
    $legacyInstaller = "$test\Aurora Installer"
    $legacyApp = "$test\Aurora Privacy"
    $legacyAddOn = "$test\Aurora Privacy Add-on"
    $applicationDirectory = "$test\Program Files\Aurora\Privacy"
    $addOnDirectory = "$test\Program Files\Aurora\Privacy Add-on"
    foreach ($scope in 'Application','AddOn') {
        $from = if ($scope -eq 'Application') {$legacyInstaller} else {$legacyAddOn}
        $to = if ($scope -eq 'Application') {"$app\Installer"} else {$addOnDirectory}
        $env:AURORA_PRIVACY_SETUP_APP = if ($scope -eq 'Application') {$app} else {$to}
        $env:AURORA_PREVIOUS_UNINSTALLER = "$from\unins000.exe"
        [void][IO.Directory]::CreateDirectory($from)
        foreach ($ext in 'dat','exe') { [IO.File]::WriteAllText("$from\unins000.$ext",$ext) }
        if ((Prepare-Uninstaller) -ne 10 -or (Prepare-Uninstaller) -ne 10 -or
            ![IO.File]::Exists("$from\unins000.exe") -or [IO.File]::ReadAllText("$to\unins000.dat") -ne 'dat') {
            throw 'Uninstall history migration failed'
        }
    }
    Write-Output 'PASS legacy relocation, rollback, profile, same-path upgrade, cleanup and both uninstall logs'
} finally {
    $env:AURORA_PREVIOUS_UNINSTALLER = $previousEnv
    $env:AURORA_PRIVACY_SETUP_APP = $previousApp
    if ((Split-Path -Parent (Resolve-Path -LiteralPath $test).Path) -eq $work) {
        Remove-Item -LiteralPath $test -Recurse -Force
    }
}
