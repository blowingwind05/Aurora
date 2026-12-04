#Requires -Version 7.3
# SPDX-License-Identifier: GPL-3.0-only

param(
    [Parameter(Mandatory)] [ValidateSet('win-x64', 'osx-arm64', 'osx-x64')] [string] $Runtime,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $GoExecutable = 'go',
    [string] $BuildDirectory = (Join-Path $PSScriptRoot '../desktop/obj/aurora-agent'),
    [switch] $RunTests
)

$ErrorActionPreference = 'Stop'
$go = (Get-Command $GoExecutable -CommandType Application -TotalCount 1).Source
$goVersionLine = (& $go version)
if ($LASTEXITCODE -ne 0) { throw 'Could not execute Go toolchain.' }

$windows = $Runtime -eq 'win-x64'
$targetOS = if ($windows) { 'windows' } else { 'darwin' }
$targetArch = if ($Runtime -eq 'osx-arm64') { 'arm64' } else { 'amd64' }
$targetName = if ($windows) { 'AuroraAgent.exe' } else { 'AuroraAgent' }

$BuildDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDirectory)
$OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)
if (Test-Path -LiteralPath $OutputDirectory) { throw "The output directory already exists: $OutputDirectory" }

$job = Join-Path $BuildDirectory ('build-' + [Guid]::NewGuid().ToString('N').Substring(0, 12))
$licenses = Join-Path $job 'licenses'
$null = New-Item -ItemType Directory -Force -Path $job, $licenses

$binary = Join-Path $job $targetName
Push-Location -LiteralPath $PSScriptRoot
$prevEnv = @{}
$settings = @{
    CGO_ENABLED = '0'
    GOARCH      = $targetArch
    GOOS        = $targetOS
    GOENV       = 'off'
    GOWORK      = 'off'
}
try {
    foreach ($entry in $settings.GetEnumerator()) {
        $prevEnv[$entry.Key] = [Environment]::GetEnvironmentVariable($entry.Key)
        [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value)
    }
    if ($RunTests -and (($windows -and $IsWindows) -or (-not $windows -and $IsMacOS))) {
        & $go test ./...
        if ($LASTEXITCODE -ne 0) { throw 'AuroraAgent Go tests failed.' }
    }
    $ldflags = '-s -w'
    if ($windows) { $ldflags += ' -H=windowsgui' }
    & $go build -trimpath -buildvcs=false "-ldflags=$ldflags" -o $binary ./cmd/aurora-agent
    if ($LASTEXITCODE -ne 0) { throw 'Building AuroraAgent failed.' }
    $goRoot = & $go env GOROOT
} finally {
    Pop-Location
    foreach ($entry in $prevEnv.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($entry.Key, $entry.Value)
    }
}

$goLicense = Join-Path $goRoot 'LICENSE'
if (Test-Path -LiteralPath $goLicense -PathType Leaf) {
    Copy-Item -LiteralPath $goLicense -Destination (Join-Path $licenses 'Go.txt')
}
Copy-Item -LiteralPath (Join-Path $PSScriptRoot '../LICENSE') -Destination (Join-Path $licenses 'Aurora.txt')

@"
AuroraAgent 0.8.0 (AURORA/AGENT/1)
Aurora sources and build recipe: agent/
Toolchain: $goVersionLine ($targetOS/$targetArch)
SHA-256: $((Get-FileHash -LiteralPath $binary -Algorithm SHA256).Hash)
"@ | Set-Content -LiteralPath (Join-Path $licenses 'SOURCE.txt') -Encoding utf8NoBOM

$null = New-Item -ItemType Directory -Path $OutputDirectory
Copy-Item -LiteralPath $binary, $licenses -Destination $OutputDirectory -Recurse
Get-Item -LiteralPath (Join-Path $OutputDirectory $targetName)
