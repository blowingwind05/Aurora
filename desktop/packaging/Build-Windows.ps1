#Requires -Version 7.3

param(
    [Parameter(Mandatory)][string] $StreamerDirectory,
    [Parameter(Mandatory)][string] $SunshineDirectory,
    [Parameter(Mandatory)][string] $TailscaleDirectory,
    [string] $Qmake = 'qmake',
    [string] $GamepadInstaller,
    [string] $VirtualDisplayDriverDirectory,
    [switch] $SkipVirtualDisplayDriver,
    [switch] $Setup,
    [string] $PatchBaseDirectory,
    [string] $PatchContextPath,
    [string] $InnoSetupCompiler,
    [string] $OutputDirectory,
    [string] $OpenSsl3BinDir
)

$ErrorActionPreference = 'Stop'
$localRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '../../.local'))
$localQt = Join-Path $localRoot 'toolchains/qt/6.6.3/msvc2019_64/bin/qmake.exe'
if (!$PSBoundParameters.ContainsKey('Qmake') -and (Test-Path -LiteralPath $localQt)) { $Qmake = $localQt }
$desktop = Split-Path -Parent $PSScriptRoot
if (-not $IsWindows -or $env:VSCMD_ARG_TGT_ARCH -ne 'x64' -or
    -not (Get-Command cl.exe -CommandType Application -ErrorAction SilentlyContinue)) {
    throw 'Run from the Visual Studio x64 developer shell.'
}

$StreamerDirectory = (Resolve-Path -LiteralPath $StreamerDirectory).Path
$SunshineDirectory = (Resolve-Path -LiteralPath $SunshineDirectory).Path
$TailscaleDirectory = (Resolve-Path -LiteralPath $TailscaleDirectory).Path
$serviceBinary = Join-Path $SunshineDirectory 'AuroraHostService.exe'
$includeHostService = Test-Path -LiteralPath $serviceBinary -PathType Leaf
$python = (Get-Command python -CommandType Application -TotalCount 1).Source
& $python (Join-Path $PSScriptRoot 'WindowsStreamerDeps.py') verify $StreamerDirectory
if ($LASTEXITCODE -ne 0) { throw 'Rebuild the Windows streamer with Build-Windows-Streamer.ps1 before packaging.' }
$cmake = (Get-Command cmake -CommandType Application -TotalCount 1).Source
$ninja = Get-Command ninja.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
$generator = if ($ninja) { 'Ninja' } else { 'NMake Makefiles' }

# Select the same Qt SDK that was used to deploy the streamer.
$qt = (Get-Command $Qmake -CommandType Application -TotalCount 1).Source
$qtVersion = & $qt -query QT_VERSION
if ($LASTEXITCODE -ne 0 -or $qtVersion -notmatch '^[56]\.') { throw 'Select a Qt 5 or Qt 6 qmake.' }
$qtMajor = $qtVersion.Split('.')[0]
$qtPrefix = & $qt -query QT_INSTALL_PREFIX
if ($LASTEXITCODE -ne 0 -or -not $qtPrefix) { throw 'The selected qmake did not return its installation prefix.' }
$qtPackage = Join-Path $qtPrefix "lib/cmake/Qt$qtMajor"
if (-not (Test-Path -LiteralPath (Join-Path $qtPackage "Qt${qtMajor}Config.cmake") -PathType Leaf)) {
    throw "Qt $qtMajor development files were not found under the selected qmake prefix: $qtPrefix"
}

if ($Setup -or $includeHostService) {
    $localInno = Join-Path $localRoot 'toolchains/inno/ISCC.exe'
    if (!$InnoSetupCompiler -and (Test-Path -LiteralPath $localInno)) { $InnoSetupCompiler = $localInno }
    if (-not $InnoSetupCompiler) {
        $compiler = Get-Command ISCC.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($compiler) { $InnoSetupCompiler = $compiler.Source }
        else {
            $InnoSetupCompiler = @(
                "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
                "$env:ProgramFiles/Inno Setup 6/ISCC.exe"
            ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
        }
    }
    if (-not $InnoSetupCompiler -or -not (Test-Path -LiteralPath $InnoSetupCompiler -PathType Leaf)) {
        throw 'Inno Setup compiler not found. Pass -InnoSetupCompiler with the path to ISCC.exe.'
    }
    $InnoSetupCompiler = (Resolve-Path -LiteralPath $InnoSetupCompiler).Path
}

$gamepadInstallerName = 'ViGEmBus_1.22.0_x64_x86_arm64.exe'
$gamepadInstallerUrl = "https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/$gamepadInstallerName"
$gamepadInstallerSha256 = '89220A7865076B342892F98865F3499FB7C4CFD673159E89D352C360FD014C6A'
if ($GamepadInstaller) {
    $GamepadInstaller = (Resolve-Path -LiteralPath $GamepadInstaller).Path
} else {
    $GamepadInstaller = Join-Path $localRoot "deps/ViGEmBus/$gamepadInstallerName"
    if (-not (Test-Path -LiteralPath $GamepadInstaller -PathType Leaf)) {
        $null = New-Item -ItemType Directory -Path (Split-Path -Parent $GamepadInstaller) -Force
        $temporaryInstaller = $GamepadInstaller + '.' + [Guid]::NewGuid().ToString('N') + '.download'
        try {
            $ProgressPreference = 'SilentlyContinue'
            Invoke-WebRequest -UseBasicParsing -Uri $gamepadInstallerUrl -OutFile $temporaryInstaller -TimeoutSec 90
            if ((Get-FileHash -LiteralPath $temporaryInstaller -Algorithm SHA256).Hash -ne $gamepadInstallerSha256) {
                throw 'The downloaded ViGEmBus installer failed SHA-256 verification.'
            }
            Move-Item -LiteralPath $temporaryInstaller -Destination $GamepadInstaller -Force
        } finally {
            if (Test-Path -LiteralPath $temporaryInstaller -PathType Leaf) {
                Remove-Item -LiteralPath $temporaryInstaller
            }
        }
    }
}
if ((Get-FileHash -LiteralPath $GamepadInstaller -Algorithm SHA256).Hash -ne $gamepadInstallerSha256) {
    throw 'The ViGEmBus installer failed SHA-256 verification. Supply an unmodified official 1.22.0 installer.'
}

if ($SkipVirtualDisplayDriver -and $VirtualDisplayDriverDirectory) {
    throw 'Choose either -SkipVirtualDisplayDriver or -VirtualDisplayDriverDirectory.'
}
$virtualDisplay = $null
if (-not $SkipVirtualDisplayDriver) {
    $virtualDisplay = & (Join-Path $PSScriptRoot 'Get-VirtualDisplayDriver.ps1') `
        -CacheDirectory (Join-Path $localRoot 'deps/MttVDD-26.12.3') `
        -VirtualDisplayDriverDirectory $VirtualDisplayDriverDirectory
}

$repository = Split-Path -Parent $desktop
$output = if ($OutputDirectory) { [IO.Path]::GetFullPath($OutputDirectory) }
          else { Join-Path $repository 'dist/Aurora-0.8-source-integrated' }
if ((Test-Path -LiteralPath $output) -or (Test-Path -LiteralPath ($output + '-setup'))) {
    $output += '-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
}
# Keep the build path short for MSVC's generated Qt object paths.
$build = Join-Path $desktop ('obj/w-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$buildVirtualDisplay = if ($virtualDisplay) { 'ON' } else { 'OFF' }
& $cmake -S $desktop -B $build -G $generator '-DCMAKE_BUILD_TYPE=Release' '-DCMAKE_EXE_LINKER_FLAGS=/Brepro' `
    "-DCMAKE_PREFIX_PATH=$qtPrefix" "-DQT_DIR=$qtPackage" "-DQt${qtMajor}_DIR=$qtPackage" `
    "-DAURORA_BUILD_VIRTUAL_DISPLAY_SETUP=$buildVirtualDisplay"
if ($LASTEXITCODE -ne 0) { throw 'Configuring the native Aurora launcher failed.' }
if ($Setup -or $includeHostService) {
    $cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') -Raw
    if ($cache -notmatch '(?m)^CMAKE_PROJECT_VERSION:[^=]+=(?<version>[0-9]+(?:\.[0-9]+){1,3})\r?$') {
        throw 'Could not read the Aurora project version for Inno Setup.'
    }
    $auroraVersion = $Matches.version
}

$buildArgs = @('--build', $build, '--config', 'Release', '--target', 'Aurora')
if ($virtualDisplay) { $buildArgs += 'AuroraVirtualDisplaySetup' }
if ($ninja) {
    $buildArgs += @('--parallel', [string][Math]::Min(8, [Environment]::ProcessorCount))
}
& $cmake @buildArgs
if ($LASTEXITCODE -ne 0) { throw 'Building the native Aurora launcher failed.' }

$assembler = Join-Path $PSScriptRoot 'Build-NativeDesktop.py'
$assembleArgs = @(
    'windows', '--launcher', (Join-Path $build 'bin/Aurora.exe'),
    '--streamer-directory', $StreamerDirectory,
    '--sunshine-directory', $SunshineDirectory,
    '--tailscale-directory', $TailscaleDirectory,
    '--qt-bin', (Split-Path -Parent $qt),
    '--output', $output
)
if ($OpenSsl3BinDir) { $assembleArgs += @('--openssl3-bin-dir', $OpenSsl3BinDir) }
& $python $assembler @assembleArgs
if ($LASTEXITCODE -ne 0) { throw 'Assembling the native Aurora package failed.' }
& $python (Join-Path $PSScriptRoot 'WindowsStreamerDeps.py') package $output
if ($LASTEXITCODE -ne 0) { throw 'Packaged Windows streamer dependency verification failed.' }

$gamepadDirectory = Join-Path $output 'Components/ViGEmBus'
$null = New-Item -ItemType Directory -Force -Path $gamepadDirectory
$bundledInstaller = Join-Path $gamepadDirectory $gamepadInstallerName
Copy-Item -LiteralPath $GamepadInstaller -Destination $bundledInstaller
if ((Get-FileHash -LiteralPath $bundledInstaller -Algorithm SHA256).Hash -ne $gamepadInstallerSha256) {
    Remove-Item -LiteralPath $bundledInstaller
    throw 'The bundled ViGEmBus installer failed SHA-256 verification.'
}
Copy-Item -LiteralPath (Join-Path $desktop 'licenses/ViGEmBus.LICENSE.txt') -Destination (Join-Path $gamepadDirectory 'LICENSE.txt')

$applicationSetupDefines = @()
if ($virtualDisplay) {
    $driverDirectory = Join-Path $output 'Components/VirtualDisplay'
    $null = New-Item -ItemType Directory -Path $driverDirectory
    foreach ($name in $virtualDisplay.FileNames) {
        Copy-Item -LiteralPath (Join-Path $virtualDisplay.Directory $name) -Destination $driverDirectory
    }
    $driverTool = Join-Path $build 'bin/AuroraVirtualDisplaySetup.exe'
    Copy-Item -LiteralPath $driverTool -Destination (Join-Path $output 'Install Virtual Display.exe')
    Copy-Item -LiteralPath $driverTool -Destination (Join-Path $output 'Remove Virtual Display.exe')
    $applicationSetupDefines += '/DAuroraVirtualDisplay=1'
}

function New-EmbeddedSetupCommand([string] $Source, [string] $Bootstrap, [string] $Include) {
    $scriptBytes = [IO.File]::ReadAllBytes($Source)
    $compressed = [IO.MemoryStream]::new()
    try {
        $zip = [IO.Compression.GZipStream]::new($compressed, [IO.Compression.CompressionMode]::Compress, $true)
        try { $zip.Write($scriptBytes, 0, $scriptBytes.Length) } finally { $zip.Dispose() }
        $data = [Convert]::ToBase64String($compressed.ToArray())
    } finally { $compressed.Dispose() }
    # Only this fixed loader and base64 data appear on the PowerShell command line.
    $command = $Bootstrap.Replace('__SCRIPT__', $data).Trim() -replace '\r?\n', '; '
    if ($command.Length -gt 29000) { throw "The embedded Setup command for $Source exceeds the Windows command line limit." }
    $chunks = for ($offset = 0; $offset -lt $command.Length; $offset += 200) {
        "'" + $command.Substring($offset, [Math]::Min(200, $command.Length - $offset)).Replace("'", "''") + "'"
    }
    $separator = [Environment]::NewLine + '    + '
    [IO.File]::WriteAllText($Include, '  Result := ' + ($chunks -join $separator) + ';', [Text.Encoding]::ASCII)
}

function New-HostSetup([string] $hostDirectory, [string] $build, [bool] $includeHostService,
                       [string] $auroraVersion, [string] $InnoSetupCompiler, [string] $icon, [string] $packaging) {
    $hostSetupDefines = @()
    $payloadHash = ''
    if ($includeHostService) {
        $payload = Join-Path $build 'AuroraHostServicePayload.zip'
        $archive = [IO.Compression.ZipFile]::Open($payload, 'Create')
        try {
            $assets = Join-Path $hostDirectory 'assets'
            $assetEntries = @(Get-Item -LiteralPath $assets -Force) + @(Get-ChildItem -LiteralPath $assets -Recurse -Force)
            $files = @(Get-Item -LiteralPath (Join-Path $hostDirectory 'AuroraHostService.exe'),
                (Join-Path $hostDirectory 'AuroraHost.exe'), (Join-Path $hostDirectory 'zlib1.dll') -Force) + $assetEntries
            $lines = foreach ($file in $files) {
                if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) {
                    throw "The host service payload cannot contain a filesystem link: $($file.FullName)"
                }
                if ($file.PSIsContainer) { continue }
                $entry = [IO.Path]::GetRelativePath($hostDirectory, $file.FullName).Replace('\', '/')
                $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
                "$hash $($file.Length) $entry"
            }
            # Setup binds the manifest. Components/Host carries the only copy of the files.
            [Array]::Sort($lines, [StringComparer]::Ordinal)
            $manifest = $archive.CreateEntry('SHA256SUMS.txt')
            $manifest.LastWriteTime = [DateTimeOffset]::new(2000,1,1,0,0,0,[TimeSpan]::Zero)
            $writer = [IO.StreamWriter]::new($manifest.Open(), [Text.UTF8Encoding]::new($false))
            try { $writer.Write($lines -join "`n") } finally { $writer.Dispose() }
        } finally { $archive.Dispose() }
        $payloadHash = (Get-FileHash -LiteralPath $payload -Algorithm SHA256).Hash
        $hostSetupDefines += "/DAuroraHostServicePayload=$payload"
    }
    $hostBootstrap = @'
$ErrorActionPreference = 'Stop'
$data = [IO.MemoryStream]::new([Convert]::FromBase64String('__SCRIPT__'))
$zip = [IO.Compression.GZipStream]::new($data, [IO.Compression.CompressionMode]::Decompress)
$reader = [IO.StreamReader]::new($zip)
try { $program = $reader.ReadToEnd() } finally { $reader.Dispose() }
& ([scriptblock]::Create($program)) -Mode $env:AURORA_HOST_SETUP_MODE -AppDirectory $env:AURORA_HOST_SETUP_APP -SourceDirectory $env:AURORA_HOST_SETUP_SOURCE -Payload $env:AURORA_HOST_SETUP_PAYLOAD -PayloadHash '__HASH__' -MigratePairs:($env:AURORA_HOST_SETUP_MIGRATE -eq '1') -ReuseInstalled:($env:AURORA_HOST_SETUP_REUSE -eq '1')
'@
    $hostCommand = Join-Path $build 'HostServiceCommand.iss'
    $hostBootstrap = $hostBootstrap.Replace('__HASH__', $payloadHash)
    New-EmbeddedSetupCommand (Join-Path $packaging 'Install-HostService.ps1') $hostBootstrap $hostCommand
    $hostSetupDefines += "/DAuroraHostServiceCommandInclude=$hostCommand"
    if ($includeHostService) {
        $portableArgs = $hostSetupDefines + @(
            '/DAuroraPortableHostProvisioner=1', "/DAuroraIcon=$icon", "/DAuroraVersion=$auroraVersion", "/O$hostDirectory"
        )
        & $InnoSetupCompiler @portableArgs (Join-Path $packaging 'AuroraSetup.iss') | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "Compiling the bundled host service provisioner failed ($LASTEXITCODE)." }
        [IO.File]::WriteAllText((Join-Path $hostDirectory 'portable-host-setup'), '')
    }
    return $hostSetupDefines
}

$hostSetupDefines = @()
if ($Setup -or $includeHostService) {
    $icon = Join-Path $desktop 'Assets/Aurora.ico'
    $hostSetupDefines = @(New-HostSetup (Join-Path $output 'Components/Host') $build $includeHostService `
        $auroraVersion $InnoSetupCompiler $icon $PSScriptRoot)
}

$checksums = Join-Path $PSScriptRoot 'Artifact-Checksums.ps1'
if (!$Setup) { & $checksums -Path $output | Out-Null }
if ($Setup) {
    $setupOutput = $output + '-setup'
    $overlaySource = Join-Path $desktop 'runtime/host/privacy-overlay'
    $overlayBuild = Join-Path $build 'privacy-overlay'
    $overlayBin = Join-Path $overlayBuild 'bin'
    & $cmake -S $overlaySource -B $overlayBuild -G $generator '-DCMAKE_BUILD_TYPE=Release' `
        '-DCMAKE_EXE_LINKER_FLAGS=/Brepro' '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded' "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=$overlayBin"
    if ($LASTEXITCODE -ne 0) { throw 'Configuring the native privacy overlay failed.' }
    & $cmake --build $overlayBuild --config Release --target AuroraPrivacyOverlay
    if ($LASTEXITCODE -ne 0) { throw 'Building the native privacy overlay failed.' }
    $overlay = Join-Path $overlayBin 'AuroraPrivacyOverlay.exe'
    $overlayHash = (Get-FileHash -LiteralPath $overlay -Algorithm SHA256).Hash

    # Track embedded inputs separately. The portable wrapper and ZIP include
    # timestamps; compare service binaries and assets, not their containers.
    function Get-InputDigest([string[]] $Paths) {
        $hashes = foreach ($path in $Paths) { (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash }
        [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::ASCII.GetBytes(($hashes -join ''))))
    }
    $privacyInputs = @($overlay, "$PSScriptRoot/Install-PrivacyOverlay.ps1", "$PSScriptRoot/PrivacyOverlaySetup.issinc")
    $hostInputs = @("$PSScriptRoot/Install-HostService.ps1")
    if ($includeHostService) { $hostInputs += $serviceBinary }
    [ordered]@{
        version = $auroraVersion
        system = Get-InputDigest ($privacyInputs + $hostInputs + "$PSScriptRoot/AuroraSetup.iss")
        privacy = Get-InputDigest $privacyInputs
        host = Get-InputDigest $hostInputs
    } | ConvertTo-Json -Compress | Set-Content -LiteralPath "$output/AuroraWindows.json" -Encoding utf8
    & $checksums -Path $output | Out-Null

    # Both Setup and Uninstall carry the same code. No installed script is executed.
    $provisioning = [IO.File]::ReadAllBytes((Join-Path $PSScriptRoot 'Install-PrivacyOverlay.ps1'))
    $compressed = [IO.MemoryStream]::new()
    try {
        $zip = [IO.Compression.GZipStream]::new($compressed, [IO.Compression.CompressionMode]::Compress, $true)
        try { $zip.Write($provisioning, 0, $provisioning.Length) } finally { $zip.Dispose() }
        $data = [Convert]::ToBase64String($compressed.ToArray())
    } finally { $compressed.Dispose() }
    $bootstrap = @'
$ErrorActionPreference = 'Stop'
$data = [IO.MemoryStream]::new([Convert]::FromBase64String('__SCRIPT__'))
$zip = [IO.Compression.GZipStream]::new($data, [IO.Compression.CompressionMode]::Decompress)
$reader = [IO.StreamReader]::new($zip)
try { $program = $reader.ReadToEnd() } finally { $reader.Dispose() }
& ([scriptblock]::Create($program)) -Mode $env:AURORA_PRIVACY_SETUP_MODE -Scope '__SCOPE__' `
    -PayloadDirectory $env:AURORA_PRIVACY_SETUP_PAYLOAD -PayloadHash '__PAYLOAD_HASH__'
'@
    $bootstrap = $bootstrap.Replace('__SCRIPT__', $data).Replace('__PAYLOAD_HASH__', $overlayHash)
    $installerScopes = [ordered]@{ AuroraSetup = 'Application'; AuroraPrivacySetup = 'AddOn' }
    $setupPackages = foreach ($installer in $installerScopes.GetEnumerator()) {
        $program = $bootstrap.Replace('__SCOPE__', $installer.Value)
        $command = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($program))
        if ($command.Length -gt 29000) { throw 'The privacy overlay installer command exceeds the Windows command line limit.' }
        $include = Join-Path $overlayBuild "$($installer.Key)PrivacyCommand.iss"
        # Keep each Pascal string literal short for Inno's compiler.
        $chunks = for ($offset = 0; $offset -lt $command.Length; $offset += 200) {
            "'" + $command.Substring($offset, [Math]::Min(200, $command.Length - $offset)) + "'"
        }
        [IO.File]::WriteAllText($include, '  Result := ' + ($chunks -join " +`r`n    ") + ";`r`n", [Text.Encoding]::ASCII)

        $script = Join-Path $PSScriptRoot "$($installer.Key).iss"
        $compilerArgs = @(
            "/DAuroraSourceDir=$output", "/DAuroraIcon=$icon", "/DAuroraVersion=$auroraVersion",
            "/DAuroraPrivacyOverlay=$overlay", "/DAuroraPrivacyOverlaySha256=$overlayHash",
            "/DAuroraPrivacyCommandInclude=$include", "/O$setupOutput"
        )
        if ($installer.Key -eq 'AuroraSetup') { $compilerArgs += $applicationSetupDefines + $hostSetupDefines }
        & $InnoSetupCompiler @compilerArgs $script | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "$($installer.Key) compilation failed ($LASTEXITCODE)." }
        $leaf = if ($installer.Key -eq 'AuroraSetup') { "Aurora-$auroraVersion-Setup.exe" } else { "$($installer.Key).exe" }
        $setupPackage = Join-Path $setupOutput $leaf
        & $checksums -Path $setupPackage | Out-Null
        Get-Item -LiteralPath $setupPackage
        if ($installer.Key -eq 'AuroraSetup') {
            # Reuse the exact payloads and defines from this Setup in a separate CI step.
            $context = @{
                Target = $output
                Setup = $setupPackage
                Compiler = $InnoSetupCompiler
                Defines = @($compilerArgs | Where-Object { $_ -clike '/D*' })
            }
            if ($PatchContextPath) {
                $context | ConvertTo-Json | Set-Content -LiteralPath $PatchContextPath -Encoding utf8
            }
            if ($PatchBaseDirectory) {
                . "$PSScriptRoot/WindowsPatchWindow.ps1"
                Invoke-WindowsPatchWindow @context -LocalBase $PatchBaseDirectory
            }
        }
    }
}
Get-Item -LiteralPath (Join-Path $output 'Aurora.exe')
if ($Setup) { $setupPackages }
