#Requires -Version 7.3

param(
    [ValidateSet('arm64', 'x64')]
    [string] $Architecture = 'arm64',
    [string] $Qmake = 'qmake',
    [string] $TailscaleDirectory,
    [switch] $WithoutStreamer,
    [switch] $WithoutHost,
    [string] $StreamerContents,
    [string] $HostApp
)

$ErrorActionPreference = 'Stop'
if (-not $IsMacOS) { throw 'Build Aurora with the Qt 6 toolchain on macOS.' }

function Invoke-Native {
    $command, $arguments = $args
    & $command @arguments
    if ($LASTEXITCODE -ne 0) { throw "$command failed ($LASTEXITCODE)." }
}

if ($TailscaleDirectory) {
    $TailscaleDirectory = (Resolve-Path -LiteralPath $TailscaleDirectory).Path
    foreach ($file in @('AuroraTailnet', 'licenses/SOURCE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $TailscaleDirectory $file) -PathType Leaf)) {
            throw "The Tailscale build is missing $file."
        }
    }
}

if ($WithoutStreamer -and ($StreamerContents -or $HostApp)) {
    throw 'A shell-only package cannot use a prebuilt streamer or host.'
}
if ($WithoutHost -and $HostApp) { throw 'A controller package cannot use a prebuilt host.' }
if ($StreamerContents) { $StreamerContents = (Resolve-Path -LiteralPath $StreamerContents).Path }
if ($HostApp) { $HostApp = (Resolve-Path -LiteralPath $HostApp).Path }

if (-not $StreamerContents) {
    $qmakePath = (Get-Command $Qmake -CommandType Application -TotalCount 1).Source
}
$desktop = Split-Path -Parent $PSScriptRoot
$repository = Split-Path -Parent $desktop
$variant = if ($WithoutStreamer) { 'shell' } elseif ($WithoutHost) { 'controller' } else { 'integrated' }
$output = Join-Path $repository "dist/macos-$Architecture-$variant"
$bundle = Join-Path $output 'Aurora.app'
$zipName = "Aurora-macOS-$Architecture-$variant.zip"
$zip = Join-Path $repository "dist/$zipName"
$dmgName = "Aurora-macOS-$Architecture-$variant.dmg"
$dmg = Join-Path $repository "dist/$dmgName"
$plist = Join-Path $PSScriptRoot 'Info.plist'
$work = Join-Path $output ('.build-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Force -Path $work

try {
    $stagedBundle = Join-Path $work 'Aurora.app'
    $stagedZip = Join-Path $work $zipName
    $stagedDmg = Join-Path $work $dmgName
    $assemble = @((Join-Path $PSScriptRoot 'Build-NativeDesktop.py'), 'macos',
        '--architecture', $Architecture, '--output', $stagedBundle)
    if ($TailscaleDirectory) {
        $assemble += @('--tailscale-directory', $TailscaleDirectory)
    }

    if ($WithoutStreamer) {
        $nativeArch = if ($Architecture -eq 'x64') { 'x86_64' } else { 'arm64' }
        $qtPrefix = Invoke-Native $qmakePath -query QT_INSTALL_PREFIX
        $qtBin = Invoke-Native $qmakePath -query QT_HOST_BINS
        $minimumOS = Invoke-Native /usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' $plist
        $jobs = Invoke-Native /usr/sbin/sysctl -n hw.logicalcpu
        $launcherBuild = Join-Path $work 'launcher'
        Invoke-Native cmake -S $desktop -B $launcherBuild -DCMAKE_BUILD_TYPE=Release `
            "-DCMAKE_PREFIX_PATH=$qtPrefix" "-DCMAKE_OSX_ARCHITECTURES=$nativeArch" "-DCMAKE_OSX_DEPLOYMENT_TARGET=$minimumOS"
        Invoke-Native cmake --build $launcherBuild --config Release --target Aurora --parallel $jobs
        $assemble += @('--without-streamer', '--qt-bin', $qtBin, '--launcher', (Join-Path $launcherBuild 'bin/Aurora'))
    }
    else {
        if (-not $StreamerContents) {
            $StreamerContents = Join-Path $work 'Streamer.app/Contents'
            $null = New-Item -ItemType Directory -Force -Path (Join-Path $StreamerContents 'MacOS')
            Copy-Item -LiteralPath $plist -Destination $StreamerContents
            Invoke-Native /bin/bash (Join-Path $PSScriptRoot 'Build-Mac-Streamer.sh') `
                $Architecture $StreamerContents $qmakePath
        }
        $assemble += @('--streamer-contents', $StreamerContents)
        if (-not $WithoutHost) {
            if (-not $HostApp) {
                $hostStage = Join-Path $work 'Host'
                Invoke-Native /bin/bash (Join-Path $PSScriptRoot 'Build-Mac-Sunshine.sh') `
                    $Architecture $hostStage
                $HostApp = Join-Path $hostStage 'Helpers/AuroraHost.app'
            }
            $assemble += @('--host-app', $HostApp)
        }
    }

    Invoke-Native python3 @assemble | Out-Host
    Invoke-Native /bin/bash (Join-Path $PSScriptRoot 'Install-Mac-Sparkle.sh') $stagedBundle $Architecture
    Invoke-Native python3 (Join-Path $PSScriptRoot 'Verify-Mac-Sparkle.py') $stagedBundle
    Invoke-Native /bin/bash (Join-Path $PSScriptRoot 'Sign-Mac-App.sh') $stagedBundle
    Invoke-Native /usr/bin/ditto -c -k --sequesterRsrc --keepParent $stagedBundle $stagedZip
    & (Join-Path $PSScriptRoot 'Artifact-Checksums.ps1') -Path $stagedZip | Out-Null
    Invoke-Native /bin/bash (Join-Path $PSScriptRoot 'Build-Mac-Dmg.sh') $stagedBundle $stagedDmg
    & (Join-Path $PSScriptRoot 'Artifact-Checksums.ps1') -Path $stagedDmg | Out-Null

    if (Test-Path -LiteralPath $bundle) {
        $previous = Join-Path $output ("Aurora-" + [Guid]::NewGuid().ToString('N') + ".app")
        Move-Item -LiteralPath $bundle -Destination $previous
    }
    Move-Item -LiteralPath $stagedBundle -Destination $bundle
    Move-Item -LiteralPath $stagedZip -Destination $zip -Force
    Move-Item -LiteralPath "$stagedZip.sha256" -Destination "$zip.sha256" -Force
    Move-Item -LiteralPath $stagedDmg -Destination $dmg -Force
    Move-Item -LiteralPath "$stagedDmg.sha256" -Destination "$dmg.sha256" -Force
}
finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}

Get-Item -LiteralPath $zip
Get-Item -LiteralPath $dmg
