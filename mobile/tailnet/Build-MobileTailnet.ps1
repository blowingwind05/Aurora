#Requires -Version 7.3
# Builds AuroraTailnet Mobile in-process library (.so for Android, .a/.h for iOS)
# Reuses shared/tailnet with mobile/tailnet multi-account and C-ABI bindings.

param(
    [ValidateSet('host-test', 'android-arm64', 'android-x64', 'ios-arm64', 'ios-sim-arm64')]
    [string] $Runtime = 'host-test',
    [string] $OutputDirectory = (Join-Path $PSScriptRoot '../obj/tailnet-mobile'),
    [string] $SourceDirectory,
    [string] $GoExecutable = (Join-Path $HOME 'sdk/go1.27.4/bin/go.exe'),
    [string] $NdkDirectory,
    [string] $BuildDirectory = (Join-Path $PSScriptRoot '../../desktop/obj/aurora-tsnet'),
    [switch] $RunTests
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../../shared/tailnet/Source.ps1')

$localRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../.local'))
$go = Join-Path $localRoot 'toolchains/go/1.27.4/bin/go.exe'
if ($IsWindows -and !$PSBoundParameters.ContainsKey('GoExecutable') -and (Test-Path -LiteralPath $go)) { $GoExecutable = $go }
if (!$SourceDirectory -and (Test-Path -LiteralPath "$localRoot/deps/tailscale/.git")) { $SourceDirectory = "$localRoot/deps/tailscale" }
if (-not (Test-Path -LiteralPath $GoExecutable)) {
    $GoExecutable = (Get-Command 'go' -CommandType Application -TotalCount 1).Source
}

$BuildDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($BuildDirectory)
$OutputDirectory = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)

$job = Join-Path $BuildDirectory ('mobile-' + [Guid]::NewGuid().ToString('N').Substring(0, 10))
$source = Join-Path $job 'src'
$null = New-Item -ItemType Directory -Force -Path $job

$origin = if ($SourceDirectory) { (Resolve-Path -LiteralPath $SourceDirectory).Path } else { 'https://github.com/tailscale/tailscale.git' }
$hooks = Join-Path $job 'no-hooks'
$clone = @('-c', 'credential.helper=', '-c', "core.hooksPath=$hooks", 'clone', '--quiet', '--no-checkout')
if ($SourceDirectory) { $clone += @('--no-hardlinks') } else { $clone += @('--depth', '1', '--branch', "v$version") }
& git @clone -- $origin $source
if ($LASTEXITCODE -ne 0) { throw 'Could not prepare Tailscale source.' }
& git -C $source -c core.longpaths=true -c core.autocrlf=false -c "core.hooksPath=$hooks" checkout --detach --quiet $commit
if ($LASTEXITCODE -ne 0) { throw 'Unexpected Tailscale revision.' }

$package = './cmd/aurora-tailnet-mobile'
$packagePath = Join-Path $source $package
$null = New-Item -ItemType Directory -Force -Path $packagePath

Copy-AuroraTailnetSources $PSScriptRoot $packagePath

$features = '-tags=ts_omit_taildrop,ts_omit_drive,ts_omit_clientupdate,ts_omit_desktop_sessions'
$flags = "-s -w -X tailscale.com/version.shortStamp=$version -X tailscale.com/version.gitCommitStamp=$commit"

$envOverrides = @{
    GOENV = 'off'; GOWORK = 'off'; GOTOOLCHAIN = 'local'
    GOMODCACHE = (Join-Path $BuildDirectory 'modules')
    GOCACHE = (Join-Path $BuildDirectory 'cache')
}

if (!$PSBoundParameters.ContainsKey('BuildDirectory') -and (Test-Path -LiteralPath "$localRoot/cache/go/modules")) {
    $envOverrides.GOMODCACHE = Join-Path $localRoot 'cache/go/modules'
    $envOverrides.GOCACHE = Join-Path $localRoot 'cache/go/build'
}

if ($Runtime -eq 'host-test') {
    $envOverrides['CGO_ENABLED'] = '0'
} elseif ($Runtime -like 'android-*') {
    if (-not $NdkDirectory) {
        $sdk = if ($env:ANDROID_SDK_ROOT) { $env:ANDROID_SDK_ROOT } elseif ($env:ANDROID_HOME) { $env:ANDROID_HOME } elseif (Test-Path -LiteralPath "$localRoot/toolchains/android/ndk/27.3.13750724") { "$localRoot/toolchains/android" } elseif ($IsWindows) { Join-Path $env:LOCALAPPDATA 'Android/Sdk' } else { throw 'Set ANDROID_HOME or pass -NdkDirectory.' }
        $NdkDirectory = Join-Path $sdk 'ndk/27.3.13750724'
    }
    $hostTag = if ($IsWindows -or $env:OS -eq 'Windows_NT') { 'windows-x86_64' } elseif ($IsMacOS) { 'darwin-x86_64' } else { 'linux-x86_64' }
    $llvmBin = Join-Path $NdkDirectory "toolchains/llvm/prebuilt/$hostTag/bin"
    # Go splits CC on whitespace. Keep the NDK path out of the command string.
    $envOverrides['PATH'] = "$llvmBin$([IO.Path]::PathSeparator)$env:PATH"
    $envOverrides['CGO_ENABLED'] = '1'
    $envOverrides['GOOS'] = 'android'
    if ($Runtime -eq 'android-arm64') {
        $envOverrides['GOARCH'] = 'arm64'
        $envOverrides['CC'] = 'clang --target=aarch64-linux-android26'
        $abiDir = 'arm64-v8a'
    } else {
        $envOverrides['GOARCH'] = 'amd64'
        $envOverrides['CC'] = 'clang --target=x86_64-linux-android26'
        $abiDir = 'x86_64'
    }
    $envOverrides['CGO_LDFLAGS'] = '-Wl,-z,max-page-size=16384'
} elseif ($Runtime -like 'ios-*') {
    $sdk = if ($Runtime -eq 'ios-sim-arm64') { 'iphonesimulator' } else { 'iphoneos' }
    $target = if ($sdk -eq 'iphonesimulator') { 'arm64-apple-ios16.0-simulator' } else { 'arm64-apple-ios16.0' }
    $sdkPath = & xcrun --sdk $sdk --show-sdk-path
    if ($LASTEXITCODE -ne 0) { throw "Missing Xcode SDK: $sdk" }
    $envOverrides['CC'] = & xcrun --sdk $sdk --find clang
    $envOverrides['CGO_CFLAGS'] = "-target $target -isysroot `"$sdkPath`""
    $envOverrides['CGO_LDFLAGS'] = $envOverrides['CGO_CFLAGS']
    $envOverrides['CGO_ENABLED'] = '1'
    $envOverrides['GOOS'] = 'ios'
    $envOverrides['GOARCH'] = 'arm64'
}

$savedEnv = @{}
Push-Location -LiteralPath $source
try {
    foreach ($kv in $envOverrides.GetEnumerator()) {
        $savedEnv[$kv.Key] = [Environment]::GetEnvironmentVariable($kv.Key)
        [Environment]::SetEnvironmentVariable($kv.Key, $kv.Value)
    }

    if ($Runtime -eq 'host-test' -or $RunTests) {
        & $GoExecutable test -mod=readonly $features $package
        if ($LASTEXITCODE -ne 0) { throw 'AuroraTailnet mobile tests failed.' }
    }

    if ($Runtime -like 'android-*') {
        $targetDir = Join-Path $OutputDirectory $abiDir
        $null = New-Item -ItemType Directory -Force -Path $targetDir
        $outLib = Join-Path $targetDir 'libauroratailnet.so'
        & $GoExecutable build -trimpath -mod=readonly -buildvcs=false -buildmode=c-shared $features "-ldflags=$flags" -o $outLib $package
        if ($LASTEXITCODE -ne 0) { throw "Building $Runtime failed." }
        Write-Host "Built Android shared library: $outLib" -ForegroundColor Green
    } elseif ($Runtime -like 'ios-*') {
        $targetDir = Join-Path $OutputDirectory $Runtime
        $null = New-Item -ItemType Directory -Force -Path $targetDir
        $outLib = Join-Path $targetDir 'libauroratailnet.a'
        & $GoExecutable build -trimpath -mod=readonly -buildvcs=false -buildmode=c-archive $features "-ldflags=$flags" -o $outLib $package
        if ($LASTEXITCODE -ne 0) { throw "Building $Runtime failed." }
        Write-Host "Built iOS static archive: $outLib" -ForegroundColor Green
    }
} finally {
    Pop-Location
    foreach ($kv in $savedEnv.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($kv.Key, $kv.Value)
    }
    Remove-Item -LiteralPath $job -Recurse -Force -ErrorAction SilentlyContinue
}
