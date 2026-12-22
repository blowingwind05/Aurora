#Requires -Version 7.3
# Generate inputs in a fresh build directory. Never use the portable manifest
# as a list of paths to modify on the installed machine.
param(
    [Parameter(Mandatory)][string] $Base,
    [Parameter(Mandatory)][string] $Target,
    [Parameter(Mandatory)][string] $Work
)
$ErrorActionPreference = 'Stop'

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
if ($old.Stamp.system -ne $new.Stamp.system) {
    Write-Warning 'System installer inputs changed. Use full Setup.'
    return
}
$records = [Collections.Generic.List[string]]::new()
$entries = [Collections.Generic.List[string]]::new()
$removed = [Collections.Generic.List[string]]::new()
foreach ($name in ($old.Files.Keys + $new.Files.Keys | Sort-Object -Unique)) {
    $hash = $old.Files[$name] ?? ('-' * 64)
    $records.Add("$hash|$name")
    if ($hash -eq $new.Files[$name]) { continue }
    # The portable provisioner is a versioned wrapper. The actual service
    # payload (host binaries and assets) is compared independently.
    if ($name -match '^(Components\\(Host|VirtualDisplay|ViGEmBus)\\|(Install|Remove) Virtual Display\.exe$)' -and
        $name -ne 'Components\Host\AuroraHostServiceProvisioner.exe') {
        Write-Warning "System component changed ($name). Use full Setup."
        return
    }
    if (!$new.Files.ContainsKey($name)) {
        $removed.Add("  RemoveObsolete('$name', '$hash');")
        continue
    }
    $dest = '{app}'
    $parent = [IO.Path]::GetDirectoryName($name)
    if ($parent) { $dest += "\$parent" }
    $entries.Add(('Source: "{{#AuroraSourceDir}}\{0}"; DestDir: "{1}"; Flags: ignoreversion; Check: PatchAccepted' -f $name, $dest))
}
$records | Set-Content -LiteralPath "$Work/AuroraBase.txt" -Encoding utf8BOM
[IO.File]::WriteAllLines("$Work/AuroraDelta.iss", $entries, [Text.Encoding]::UTF8)
[IO.File]::WriteAllLines("$Work/AuroraRemoved.iss", $removed, [Text.Encoding]::UTF8)
Write-Host "Aurora $from -> $to, $($entries.Count) replacements/additions and $($removed.Count) removals."
return $from
