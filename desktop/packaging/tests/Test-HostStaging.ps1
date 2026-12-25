# SPDX-License-Identifier: GPL-3.0-only
# Windows PowerShell 5.1, file operations only. Called by Test-HostPayload.ps1.
param([Parameter(Mandatory)][string] $Build)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression
$errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile(
    "$PSScriptRoot\..\Install-HostService.ps1",[ref]$null,[ref]$errors)
if ($errors) { throw $errors[0] }
foreach ($fn in $ast.FindAll({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst]}, $false)) {
    if ($fn.Name -in 'Expand-ServicePayload','Add-MigrationReader') { . ([scriptblock]::Create($fn.Extent.Text)) }
}
function Import-HostSetupType([string] $Source) { Add-Type -TypeDefinition $Source }
$service = 'AuroraHostService'
$utf8 = [Text.UTF8Encoding]::new($false,$true)
$Payload = "$Build\AuroraHostServicePayload.zip"
$PayloadHash = (Get-FileHash -LiteralPath $Payload).Hash
$SourceDirectory = "$Build\portable\Components\Host"
$work = Join-Path $Build ([guid]::NewGuid().ToString('N'))
$stage = "$work\stage"
function Assert-Rejected($case) {
    $target = [IO.Directory]::CreateDirectory("$work\$case").FullName
    try { Expand-ServicePayload $target } catch { Write-Host "Rejected $case ($($_.Exception.Message))"; return }
    throw "Accepted $case"
}
try {
    [void][IO.Directory]::CreateDirectory($stage)
    $timer = [Diagnostics.Stopwatch]::StartNew()
    Expand-ServicePayload $stage
    Write-Host "Staging $($timer.ElapsedMilliseconds) ms"
    $timer.Restart()
    if (!(Expand-ServicePayload $stage -CheckInstalled)) { throw 'Matching service would be replaced.' }
    Write-Host "Checking existing image $($timer.ElapsedMilliseconds) ms"
    [IO.File]::WriteAllText("$stage\extra.dll",'extra')
    if (Expand-ServicePayload $stage -CheckInstalled) { throw 'Unexpected library accepted.' }
    [IO.File]::Delete("$stage\extra.dll")
    $files = @(Get-ChildItem -LiteralPath "$SourceDirectory\assets" -Recurse -File -Force) +
        @(Get-Item "$SourceDirectory\AuroraHostService.exe","$SourceDirectory\AuroraHost.exe","$SourceDirectory\zlib1.dll")
    if (@(Get-ChildItem $stage -Recurse -File -Force).Count -ne $files.Count) { throw 'Unexpected staged file set.' }
    foreach ($file in $files) {
        $copy = $stage + $file.FullName.Substring($SourceDirectory.Length)
        if ((Get-FileHash -LiteralPath $copy).Hash -cne (Get-FileHash -LiteralPath $file.FullName).Hash) { throw $copy }
    }
    Write-Host "Verified $($files.Count) staged files"
    $SourceDirectory = $stage
    $app = "$stage\assets\apps.json"
    $original = [IO.File]::ReadAllBytes($app)
    $original[0] = $original[0] -bxor 1
    [IO.File]::WriteAllBytes($app,$original)
    if (Expand-ServicePayload $stage -CheckInstalled) { throw 'Changed image accepted.' }
    Assert-Rejected 'same-size-tampering'
    [IO.File]::Delete($app)
    if (Expand-ServicePayload $stage -CheckInstalled) { throw 'Incomplete image accepted.' }
    Assert-Rejected 'missing'
    $null = New-Item -ItemType HardLink -Path $app -Target "$Build\portable\Components\Host\assets\apps.json"
    Assert-Rejected 'hardlink'
    [IO.File]::Delete($app)
    Copy-Item -LiteralPath "$Build\portable\Components\Host\assets\apps.json" -Destination $app
    $PayloadHash = '0' * 64
    Assert-Rejected 'manifest-digest'
    $archive = [IO.Compression.ZipArchive]::new([IO.File]::OpenRead($Payload),'Read')
    try {
        $reader = [IO.StreamReader]::new($archive.Entries[0].Open())
        try { $lines = $reader.ReadToEnd().Split([char]10) } finally { $reader.Dispose() }
    } finally { $archive.Dispose() }
    foreach ($case in 'traversal','duplicate','incomplete','stream') {
        $Payload = "$work\$case.zip"
        $rows = switch ($case) {
            traversal { $lines -replace 'assets/apps.json$', 'assets/../outside' }
            duplicate { $lines + $lines[0] }
            incomplete { $lines -notmatch 'assets/apps.json$' }
            stream { $lines -replace 'assets/apps.json$', 'assets/apps.json:ads' }
        }
        $archive = [IO.Compression.ZipArchive]::new([IO.File]::Create($Payload),'Create')
        try {
            $writer = [IO.StreamWriter]::new($archive.CreateEntry('SHA256SUMS.txt').Open(),$utf8)
            try { $writer.Write($rows -join [char]10) } finally { $writer.Dispose() }
        } finally { $archive.Dispose() }
        $PayloadHash = (Get-FileHash -LiteralPath $Payload).Hash
        Assert-Rejected $case
    }
} finally {
    if (Test-Path -LiteralPath $work) { Remove-Item -LiteralPath $work -Recurse -Force }
}
