#Requires -Version 7.3

param(
    [ValidateSet('arm64', 'x64')]
    [string] $Architecture = 'arm64',
    [string] $Qmake = 'qmake',
    [string] $TailscaleDirectory,
    [string] $AgentDirectory,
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
if ($AgentDirectory) {
    $AgentDirectory = (Resolve-Path -LiteralPath $AgentDirectory).Path
    foreach ($file in @('AuroraAgent', 'licenses/SOURCE.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $AgentDirectory $file) -PathType Leaf)) {
            throw "The AuroraAgent build is missing $file."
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
$plist = Join-Path $PSScriptRoot 'Info.plist'
$work = Join-Path $output ('.build-' + [Guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Force -Path $work

try {
    $stagedBundle = Join-Path $work 'Aurora.app'
    $stagedZip = Join-Path $work $zipName
    $assemble = @((Join-Path $PSScriptRoot 'Build-NativeDesktop.py'), 'macos',
        '--architecture', $Architecture, '--output', $stagedBundle)
    if ($TailscaleDirectory) {
        $assemble += @('--tailscale-directory', $TailscaleDirectory)
    }
    if ($AgentDirectory) {
        $assemble += @('--agent-directory', $AgentDirectory)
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
    $contents = Join-Path $stagedBundle 'Contents'
    # Seal Qt and the loose executables before signing the outer app.
    $qtPaths = @('Frameworks', 'PlugIns', 'Resources/qml' | ForEach-Object { Join-Path $contents $_ })
    Invoke-Native /usr/bin/find @qtPaths -type f -name '*.dylib' -exec /usr/bin/codesign --force --sign '-' '{}' '+'
    Invoke-Native /usr/bin/find $qtPaths[0] -depth -type d -name '*.framework' -exec /usr/bin/codesign --force --sign '-' '{}' '+'
    if ($TailscaleDirectory) {
        $tailnet = Join-Path $contents 'MacOS/AuroraTailnet'
        Invoke-Native /bin/chmod +x $tailnet
        Invoke-Native /usr/bin/codesign --force --sign '-' $tailnet
    }
    if ($AgentDirectory) {
        $agentBin = Join-Path $contents 'MacOS/AuroraAgent'
        Invoke-Native /bin/chmod +x $agentBin
        Invoke-Native /usr/bin/codesign --force --sign '-' $agentBin
    }
    if (-not $WithoutStreamer) {
        Invoke-Native /usr/bin/codesign --force --sign '-' (Join-Path $contents 'MacOS/AuroraStream')
        if (-not $WithoutHost) {
            # Keep the existing signature from the Sunshine component builder.
            Invoke-Native /usr/bin/codesign --verify --deep --strict (Join-Path $contents 'Helpers/AuroraHost.app')
        }
    }
    Invoke-Native /usr/bin/codesign --force --sign '-' $stagedBundle
    Invoke-Native /usr/bin/codesign --verify --deep --strict $stagedBundle
    Invoke-Native /usr/bin/ditto -c -k --sequesterRsrc --keepParent $stagedBundle $stagedZip
    & (Join-Path $PSScriptRoot 'Artifact-Checksums.ps1') -Path $stagedZip | Out-Null

    if (Test-Path -LiteralPath $bundle) {
        $previous = Join-Path $output ("Aurora-" + [Guid]::NewGuid().ToString('N') + ".app")
        Move-Item -LiteralPath $bundle -Destination $previous
    }
    Move-Item -LiteralPath $stagedBundle -Destination $bundle
    Move-Item -LiteralPath $stagedZip -Destination $zip -Force
    Move-Item -LiteralPath "$stagedZip.sha256" -Destination "$zip.sha256" -Force
}
finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}

Get-Item -LiteralPath $zip
