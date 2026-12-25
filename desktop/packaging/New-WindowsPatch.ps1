#Requires -Version 7.3
# Generate inputs in a fresh build directory. Never use the portable manifest
# as a list of paths to modify on the installed machine.
param(
    [Parameter(Mandatory)][string] $Base,
    [Parameter(Mandatory)][string] $Target,
    [Parameter(Mandatory)][string] $Work
)
$ErrorActionPreference = 'Stop'

# Bundle the same pinned, standalone x64 CLI that produced the frames.
function Get-PatchZstd {
    $cache = Join-Path $PSScriptRoot '../../.local/cache/windows-zstd'
    $null = New-Item -ItemType Directory -Force -Path $cache
    $name = 'zstd-v1.5.7-win64'
    $archive = Join-Path $cache "$name.zip"
    $expected = 'ACB4E8111511749DC7A3EBEDCA9B04190E37A17AFEB73F55D4425DBF0B90FAD9'
    if (!(Test-Path -LiteralPath $archive) -or (Get-FileHash -LiteralPath $archive).Hash -ne $expected) {
        $temp = Join-Path $Work 'zstd.download'
        Invoke-WebRequest "https://github.com/facebook/zstd/releases/download/v1.5.7/$name.zip" -OutFile $temp
        if ((Get-FileHash -LiteralPath $temp).Hash -ne $expected) { throw 'Unexpected Zstd archive digest.' }
        Move-Item -LiteralPath $temp -Destination $archive -Force
    }
    $cli = Join-Path $Work 'AuroraZstd.exe'
    $zip = [IO.Compression.ZipFile]::OpenRead($archive)
    try {
        [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry("$name/zstd.exe"), $cli, $true)
    } finally { $zip.Dispose() }
    if ((Get-FileHash -LiteralPath $cli).Hash -ne '8076AAE03FEAC7C66B319579E82172EED168DEED2A3F25E5E2D3C60F55E84111') {
        throw 'Unexpected Zstd executable digest.'
    }
    Copy-Item -LiteralPath "$PSScriptRoot/zstd-LICENSE.txt" -Destination $Work -Force
    return $cli
}

function Read-WindowsStage([string] $Root) {
    $Root = (Resolve-Path -LiteralPath $Root).Path
    & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $Root -Verify | Out-Host
    $stamp = Get-Content -LiteralPath "$Root/AuroraWindows.json" -Raw | ConvertFrom-Json
    if ($stamp.version -notmatch '^(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){1,3}$' -or
        $stamp.system -notmatch '^[a-f0-9]{64}$' -or !(Test-Path -LiteralPath "$Root/Aurora.exe" -PathType Leaf)) {
        throw 'Invalid Windows staging metadata.'
    }
    $files = @{}
    foreach ($file in Get-ChildItem -LiteralPath $Root -Recurse -File -Force) {
        $name = [IO.Path]::GetRelativePath($Root, $file.FullName)
        if ($name -eq 'Components\Host\portable-host-setup') { continue }
        if ($name -match '^(Installer|Privacy|Privacy Add-on|Service)(\\|$)|[{}''";:*?|<>\x00-\x1f]' -or $files.ContainsKey($name)) {
            throw "Unsafe package path: $name"
        }
        $files[$name] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    return @{ Stamp = $stamp; Files = $files }
}

$old = Read-WindowsStage $Base
$new = Read-WindowsStage $Target
$from = $old.Stamp.version
$to = $new.Stamp.version
if ([version]($from + '.0' * (4 - $from.Split('.').Count)) -ge [version]($to + '.0' * (4 - $to.Split('.').Count))) { throw 'Patch target must be newer than its base.' }
# Older packages have only a combined digest. Carry both embedded payloads for that
# transition if it differs. Later releases can update them independently.
function Test-EmbeddedChange([string] $Name) {
    if ($old.Stamp.$Name -match '^[a-f0-9]{64}$' -and $new.Stamp.$Name -match '^[a-f0-9]{64}$') {
        return $old.Stamp.$Name -ne $new.Stamp.$Name
    }
    return $old.Stamp.system -ne $new.Stamp.system
}
$components = [ordered]@{
    Host = Test-EmbeddedChange 'host'
    Privacy = Test-EmbeddedChange 'privacy'
    Display = $false
    Gamepad = $false
}
$decoder = $null
$restoredByHash = @{}
function Add-RestoredFile([string] $Id, [string] $Directory, [string] $Name, [long] $Size) {
    $entries.Add(('Source: "{{tmp}}\{0}.bin"; DestDir: "{1}"; DestName: "{2}"; ExternalSize: {3}; Flags: external ignoreversion; Check: PatchAccepted' -f $Id,$Directory,[IO.Path]::GetFileName($Name),$Size))
}
$restore = [Collections.Generic.List[string]]::new()
$records = [Collections.Generic.List[string]]::new()
$entries = [Collections.Generic.List[string]]::new()
$removed = [Collections.Generic.List[string]]::new()
foreach ($name in ($old.Files.Keys + $new.Files.Keys | Sort-Object -Unique)) {
    $hash = $old.Files[$name] ?? ('-' * 64)
    $records.Add("$hash|$name")
    if ($hash -eq $new.Files[$name]) { continue }
    # Only files deployed into the running service require a service restart.
    switch -Regex ($name) {
        '^Components\\Host\\(AuroraHost(Service)?\.exe$|zlib1\.dll$|assets\\)' { $components.Host = $true }
        '^(Components\\VirtualDisplay\\MttVDD\.(inf|cat|dll)|Install Virtual Display\.exe)$' { $components.Display = $true }
        '^Components\\ViGEmBus\\ViGEmBus_[^\\]+\.exe$' {
            if ($new.Files.ContainsKey($name)) { $components.Gamepad = $true }
        }
    }
    if (!$new.Files.ContainsKey($name)) {
        $removed.Add("  RemoveObsolete('$name', '$hash');")
        continue
    }
    $dest = '{app}'
    $parent = [IO.Path]::GetDirectoryName($name)
    if ($parent) { $dest += "\$parent" }
    $source = Join-Path $Target $name
    $size = (Get-Item -LiteralPath $source).Length
    # Launcher and streamer share runtime DLLs. Decode identical target bytes
    # once, retaining separate Inno rollback and uninstall records per path.
    if ($name -notmatch '^Components\\ViGEmBus\\' -and $restoredByHash.ContainsKey($new.Files[$name])) {
        Add-RestoredFile $restoredByHash[$new.Files[$name]] $dest $name $size
        continue
    }
    # ViGEm is extracted before [Files] runs. An external delta entry
    # cannot serve as an embedded, hash-pinned bootstrapper.
    if ($name -notmatch '^Components\\ViGEmBus\\' -and
        $old.Files.ContainsKey($name) -and $size -ge 64KB -and $size -le 128MB) {
        $basePath = Join-Path $Base $name
        $baseSize = (Get-Item -LiteralPath $basePath).Length
        if ($baseSize -gt 0 -and $baseSize -le 128MB) {
            if (!$decoder) { $decoder = Get-PatchZstd }
            $id = 'delta' + $restore.Count
            $patch = Join-Path $Work "$id.zst"
            $verify = Join-Path $Work "$id.verify"
            & $decoder -q -f -9 --long=27 "--patch-from=$basePath" $source -o $patch
            if ($LASTEXITCODE) { throw "Cannot generate delta for $name" }
            $bytes = (Get-Item -LiteralPath $patch).Length
            if ($bytes -lt $size * 0.7) {
                try {
                    & $decoder -q -f -d --long=27 "--patch-from=$basePath" $patch -o $verify
                    if ($LASTEXITCODE -or (Get-FileHash -LiteralPath $verify).Hash -ne $new.Files[$name]) {
                        throw "Cannot verify delta for $name"
                    }
                } finally { if (Test-Path -LiteralPath $verify) { Remove-Item -LiteralPath $verify } }
                $restore.Add("  RestoreDelta('$name', '$id', '$($new.Files[$name])');")
                $entries.Add(('Source: "{{#AuroraPatchDir}}\{0}.zst"; Flags: dontcopy nocompression' -f $id))
                $restoredByHash[$new.Files[$name]] = $id
                Add-RestoredFile $id $dest $name $size
                Write-Host "Zstd $name $size -> $bytes bytes"
                continue
            }
            Remove-Item -LiteralPath $patch
        }
    }
    $entries.Add(('Source: "{{#AuroraSourceDir}}\{0}"; DestDir: "{1}"; Flags: ignoreversion; Check: PatchAccepted' -f $name, $dest))
}
if ($restore.Count) {
    $restore.Insert(0, "  PrepareDecoder('$((Get-FileHash -LiteralPath $decoder).Hash)');")
    $entries.Insert(0, 'Source: "{#AuroraPatchDir}\AuroraZstd.exe"; Flags: dontcopy')
    $entries.Insert(1, 'Source: "{#AuroraPatchDir}\zstd-LICENSE.txt"; Flags: dontcopy')
}
[IO.File]::WriteAllLines("$Work/AuroraRestore.iss", $restore, [Text.Encoding]::UTF8)
$flags = @(foreach ($part in $components.Keys) {
    if ($components[$part]) {
        Write-Host "Including $part deployment in patch."
        "#define AuroraPatch$part"
    }
})
[IO.File]::WriteAllLines("$Work/AuroraPatchComponents.iss", [string[]]$flags, [Text.Encoding]::ASCII)
$records | Set-Content -LiteralPath "$Work/AuroraBase.txt" -Encoding utf8BOM
[IO.File]::WriteAllLines("$Work/AuroraDelta.iss", $entries, [Text.Encoding]::UTF8)
[IO.File]::WriteAllLines("$Work/AuroraRemoved.iss", $removed, [Text.Encoding]::UTF8)
Write-Host "Aurora $from -> $to, $(($new.Files.Keys | Where-Object { $new.Files[$_] -ne $old.Files[$_] } | Measure-Object).Count) replacements/additions ($($restoredByHash.Count) binary deltas) and $($removed.Count) removals."
return $from
