# SPDX-License-Identifier: GPL-3.0-only
# Build a patch fixture from a trusted, extracted Windows portable release.
# pwsh -File ./desktop/packaging/tests/Test-HostPayload.ps1 -PortableDirectory obj/win-delta-083/083 -ServiceBinary obj/win-delta-083/AuroraHostService.exe
# Alternatively pass -LegacyPayload obj/win-delta-083/host082.zip for the matching 082 tree.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $PortableDirectory,
    [Parameter(Mandatory,ParameterSetName='Binary')][string] $ServiceBinary,
    [Parameter(Mandatory,ParameterSetName='Archive')][string] $LegacyPayload,
    [string] $InnoSetupCompiler,
    [string] $OutputDirectory
)
#Requires -Version 7.3
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$packaging = Split-Path -Parent $PSScriptRoot
$desktop = Split-Path -Parent $packaging
$root = Split-Path -Parent $desktop
if (!$InnoSetupCompiler) { $InnoSetupCompiler = "$root/.local/toolchains/inno/ISCC.exe" }
$source = (Get-Item -LiteralPath $PortableDirectory).FullName
& "$packaging/Artifact-Checksums.ps1" -Path $source -Verify
$version = (Get-Content -LiteralPath "$source/AuroraWindows.json" -Raw | ConvertFrom-Json).version
if (!$OutputDirectory) { $OutputDirectory = "$root/obj/host-$version-$([guid]::NewGuid().ToString('N').Substring(0,8))" }
$build = [IO.Path]::GetFullPath($OutputDirectory)
if ($build.StartsWith("$source\", [StringComparison]::OrdinalIgnoreCase)) { throw 'Output must be outside the portable tree.' }
$null = New-Item -ItemType Directory -Path $build
$output = Join-Path $build 'portable'
Copy-Item -LiteralPath $source -Destination $output -Recurse -Force
$directory = "$output/Components/Host"
$binary = "$directory/AuroraHostService.exe"
if ($LegacyPayload) {
    $zip = [IO.Compression.ZipFile]::OpenRead((Get-Item -LiteralPath $LegacyPayload).FullName)
    try {
        [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry('AuroraHostService.exe'), $binary)
    } finally { $zip.Dispose() }
} else {
    Copy-Item -LiteralPath $ServiceBinary -Destination $binary
}

# Only load the two build functions. Do not run the launcher, installer or SCM.
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile("$packaging/Build-Windows.ps1",[ref]$null,[ref]$errors)
if ($errors) { throw $errors[0] }
foreach ($fn in $ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst]}, $false)) {
    if ($fn.Name -in 'New-EmbeddedSetupCommand','New-HostSetup') { . ([scriptblock]::Create($fn.Extent.Text)) }
}
$defines = @(New-HostSetup $directory $build $true $version $InnoSetupCompiler "$desktop/Assets/Aurora.ico" $packaging)
$payload = "$build/AuroraHostServicePayload.zip"
$wrapper = "$directory/AuroraHostServiceProvisioner.exe"
if ((Get-Item $wrapper).Length -gt 4MB -or (Get-Item $payload).Length -gt 1MB) { throw 'Unexpected embedded payload size.' }
$hash = (Get-FileHash -LiteralPath $payload).Hash
$include = (Get-Content -LiteralPath "$build/HostServiceCommand.iss" -Raw) -replace "'\s*\+\s*'",''
if (!$include.Contains($hash) -or !$include.Contains('AURORA_HOST_SETUP_SOURCE')) { throw 'Command binding mismatch.' }
& "$packaging/Artifact-Checksums.ps1" -Path $output | Out-Null
& "$packaging/Artifact-Checksums.ps1" -Path $output -Verify
& powershell.exe -NoProfile -NonInteractive -File "$PSScriptRoot/Test-HostStaging.ps1" -Build $build
if ($LASTEXITCODE) { throw 'Windows PowerShell staging regression failed.' }
$defines
Get-Item $wrapper,$payload,"$build/HostServiceCommand.iss" | Select-Object FullName,Length
