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
# 0.8.1 has only a combined digest. Carry both embedded payloads for that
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
        '^(Components\\VirtualDisplay\\|(Install|Remove) Virtual Display\.exe$)' { $components.Display = $true }
        '^Components\\ViGEmBus\\' { $components.Gamepad = $true }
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
Write-Host "Aurora $from -> $to, $($entries.Count) replacements/additions and $($removed.Count) removals."
return $from
