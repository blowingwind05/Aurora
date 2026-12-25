#Requires -Version 7.3
# Dot-source from the patch step only. gh binary redirection requires PowerShell 7.4+.
function Invoke-WindowsApi([string] $Path, [string] $OutFile) {
    if ([string]::IsNullOrWhiteSpace($env:GH_TOKEN)) { throw 'GH_TOKEN is required.' }
    $endpoint = "repos/$env:GITHUB_REPOSITORY/$Path"
    if ($OutFile) {
        if ($PSVersionTable.PSVersion -lt [version]'7.4') { throw 'Binary downloads require pwsh 7.4+.' }
        gh api --hostname github.com $endpoint > $OutFile
    } else {
        $json = gh api --hostname github.com $endpoint
    }
    if ($LASTEXITCODE) {
        # Actions checks the last native exit code even after a caught exception.
        $code = $LASTEXITCODE
        $global:LASTEXITCODE = 0
        throw "GitHub request failed ($code): $Path"
    }
    if (!$OutFile) { $json | ConvertFrom-Json }
}

function Read-WindowsBaselines([string] $Manifest, [string] $BaseRunId) {
    if ($BaseRunId -and $BaseRunId -cnotmatch '\A[1-9][0-9]*\z') { throw 'Invalid base_run_id.' }
    $items = (Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json).releases
    if ($items -isnot [array]) { throw 'Expected a releases array.' }
    $previous = $null
    # Count slots before validation. A bad first entry must never redirect a manual override.
    for ($i = 0; $i -lt [Math]::Min(3, $items.Count); $i++) {
        $release = $items[$i]
        try {
            if ($release.draft -or $release.prerelease) { throw 'Expected a stable release.' }
            $tag = $release.tag_name
            if ($tag -isnot [string] -or $tag -cnotmatch '\Av(0|[1-9][0-9]{0,4})(\.(0|[1-9][0-9]{0,4})){2}\z') {
                throw "Invalid Windows release tag: $tag"
            }
            $version = $tag.Substring(1)
            if ($previous -and [version]$version -ge $previous) { throw 'Expected unique releases newest first.' }
            $name = "Aurora-$version-Setup.exe"
            $assets = @($release.assets | Where-Object name -CEQ $name)
            $asset = $assets[0]
            if ($assets.Count -ne 1 -or $asset.digest -isnot [string] -or $asset.digest -notmatch '\Asha256:[a-f0-9]{64}\z' -or
                $asset.size -isnot [long] -or $asset.size -le 0 -or
                $asset.browser_download_url -isnot [string] -or $asset.browser_download_url -ne "https://github.com/$env:GITHUB_REPOSITORY/releases/download/$tag/$name") {
                throw "Expected one complete Windows Setup asset for $tag."
            }
            $id = $release.windows_run_id
            if ($i -eq 0 -and $BaseRunId) { $id = $BaseRunId }
            elseif ($null -ne $id -and ($id -isnot [long] -or $id -le 0)) { throw "Invalid windows_run_id for $tag." }
            [pscustomobject]@{ Tag = $tag; Version = $version; Asset = $asset; RunId = $id }
            $previous = [version]$version
        } catch {
            Write-Warning "Skipping Windows baseline slot $($i + 1). $_"
        }
    }
}

function Find-WindowsRuns($Release) {
    # A reusable build belongs to the dispatch run of its top-level caller.
    $paths = '.github/workflows/prepare-release.yml', '.github/workflows/build-windows.yml'
    $sha = $null
    if ($Release.RunId) {
        $runs = Invoke-WindowsApi "actions/runs/$($Release.RunId)"
    } else {
        $ref = (Invoke-WindowsApi "git/ref/tags/$($Release.Tag)").object
        if ($ref.type -eq 'tag' -and $ref.sha -cmatch '\A[a-f0-9]{40}\z') {
            $ref = (Invoke-WindowsApi "git/tags/$($ref.sha)").object
        }
        if ($ref.type -ne 'commit' -or $ref.sha -cnotmatch '\A[a-f0-9]{40}\z') { throw 'Invalid tag commit.' }
        $sha = $ref.sha
        $runs = foreach ($path in $paths) {
            $workflow = Split-Path -Leaf $path
            try {
                $result = Invoke-WindowsApi "actions/workflows/$workflow/runs?head_sha=$sha&branch=main&event=workflow_dispatch&status=success&per_page=100"
                $result.workflow_runs | Where-Object path -CEQ $path
            } catch {
                Write-Warning "Skipping $workflow lookup for $($Release.Tag). $_"
            }
        }
    }
    foreach ($run in $runs) {
        if ($run.id -cnotmatch '\A[1-9][0-9]*\z' -or ($Release.RunId -and $run.id -ne $Release.RunId) -or
            ($sha -and $run.head_sha -cne $sha) -or $run.head_repository.full_name -ne $env:GITHUB_REPOSITORY -or
            $run.head_branch -cne 'main' -or $run.path -cnotin $paths -or
            $run.event -cne 'workflow_dispatch' -or $run.conclusion -cne 'success') { continue }
        $run.id
    }
}

function Copy-WindowsReleaseFiles([string] $Setup, [IO.FileInfo[]] $Patches, [string] $Destination) {
    $ErrorActionPreference = 'Stop'
    # Only stage this invocation's accepted installers, even if older patches exist.
    $null = New-Item -ItemType Directory -Path $Destination
    foreach ($file in @($Setup) + @($Patches | ForEach-Object FullName)) {
        Copy-Item -LiteralPath $file,"$file.sha256" -Destination $Destination
        $copy = Join-Path $Destination (Split-Path -Leaf $file)
        & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $copy -Verify
    }
}

function Expand-WindowsBaseline($Release, $RunId, [string] $Work) {
    $name = 'Aurora-Windows-x64-integrated'
    $list = Invoke-WindowsApi "actions/runs/$RunId/artifacts?name=$name"
    if ($list.total_count -eq 0) { throw 'No retained artifact.' }
    $item = $list.artifacts[0]
    if ($list.total_count -ne 1 -or $list.artifacts.Count -ne 1 -or $item.name -cne $name -or
        $item.expired -ne $false -or $item.id -cnotmatch '\A[1-9][0-9]*\z' -or
        ($item.workflow_run -and $item.workflow_run.id -ne $RunId) -or
        $item.digest -cnotmatch '\Asha256:[a-f0-9]{64}\z') { throw 'Expired or invalid Windows artifact.' }

    $bundle = Join-Path $Work 'artifact.zip'
    Invoke-WindowsApi "actions/artifacts/$($item.id)/zip" $bundle
    if ((Get-FileHash -LiteralPath $bundle).Hash -ne $item.digest.Substring(7)) { throw 'Artifact digest mismatch.' }
    $portable = 'Aurora-Windows-x64-portable.zip'
    $asset = $Release.Asset
    $zip = [IO.Compression.ZipFile]::OpenRead($bundle)
    try {
        foreach ($file in $asset.name, $portable, "$portable.sha256") {
            $path = if ($file -ceq $asset.name) { "Aurora-0.8-source-integrated-setup/$file" } else { $file }
            $entries = @($zip.Entries | Where-Object FullName -CEQ $path)
            if ($entries.Count -ne 1) { throw "Expected one $file." }
            if ($file -ceq $asset.name) {
                $stream = $entries[0].Open()
                try { $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)) }
                finally { $stream.Dispose() }
                if ($entries[0].Length -ne $asset.size -or "sha256:$hash" -ne $asset.digest) {
                    throw 'Setup does not match release manifest.'
                }
            } else {
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entries[0], (Join-Path $Work $file))
            }
        }
    } finally { $zip.Dispose() }
    Remove-Item -LiteralPath $bundle
    $archive = Join-Path $Work $portable
    & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $archive -Verify | Out-Host
    $stage = Join-Path $Work 'base'
    [IO.Compression.ZipFile]::ExtractToDirectory($archive, $stage)
    Remove-Item -LiteralPath $archive
    & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $stage -Verify | Out-Host
    if ((Get-Content -Raw -LiteralPath "$stage/AuroraWindows.json" | ConvertFrom-Json).version -cne $Release.Version) {
        throw 'Portable version mismatch.'
    }
    return $stage
}

function Invoke-WindowsPatchWindow {
    [CmdletBinding()]
    param(
        [Parameter(Mandatory)][string] $Target,
        [Parameter(Mandatory)][string] $Setup,
        [Parameter(Mandatory)][string] $Compiler,
        [Parameter(Mandatory)][string[]] $Defines,
        [Parameter(Mandatory, ParameterSetName='Local')][string] $LocalBase,
        [Parameter(Mandatory, ParameterSetName='CI')][string] $Manifest,
        [Parameter(ParameterSetName='CI')][string] $BaseRunId
    )
    $ErrorActionPreference = 'Stop'
    $to = (Get-Content -Raw -LiteralPath "$Target/AuroraWindows.json" | ConvertFrom-Json).version
    $full = Get-Item -LiteralPath $Setup
    if ($LocalBase) {
        $releases = @([pscustomobject]@{Version = (Get-Content -Raw -LiteralPath "$LocalBase/AuroraWindows.json" | ConvertFrom-Json).version})
    } else {
        if ([string]::IsNullOrWhiteSpace($env:GH_TOKEN)) { throw 'GH_TOKEN is required.' }
        $releases = @(Read-WindowsBaselines $Manifest $BaseRunId)
    }
    foreach ($release in $releases) {
        if (!$LocalBase -and [version]$release.Version -ge [version]$to) { continue }
        try {
            $ids = if ($LocalBase) { 'local' } else { Find-WindowsRuns $release }
        } catch {
            Write-Warning "Skipping Windows run lookup for $($release.Tag). $_"
            continue
        }
        if (!$ids) { Write-Warning "No trusted Windows run for $($release.Tag)."; continue }
        foreach ($id in $ids) {
            $work = [IO.Directory]::CreateTempSubdirectory('aurora-patch-').FullName
            try {
                $base = $LocalBase
                if (!$LocalBase) {
                    try { $base = Expand-WindowsBaseline $release $id $work }
                    catch {
                        Write-Warning "Skipping $($release.Tag) run $id. $_"
                        continue
                    }
                }
                $from = & "$PSScriptRoot/New-WindowsPatch.ps1" -Base $base -Target $Target -Work $work
                if ($from -cne $release.Version) { throw 'Unexpected patch version.' }
                & $Compiler /Q @Defines "/O$work" "/DAuroraPatchFrom=$from" "/DAuroraPatchDir=$work" "$PSScriptRoot/AuroraSetup.iss" | Out-Host
                if ($LASTEXITCODE) { throw "Patch compilation failed ($LASTEXITCODE)." }
                $patch = Get-Item -LiteralPath "$work/Aurora-$from-to-$to-Patch.exe"
                # Require at least 20% savings on the final installer download.
                if ($patch.Length -gt $full.Length * 0.8) {
                    Write-Warning "Skipping oversized $($patch.Name) ($($patch.Length) of $($full.Length) bytes)."
                    break
                }
                $result = Move-Item -LiteralPath $patch.FullName -Destination $full.DirectoryName -PassThru
                & "$PSScriptRoot/Artifact-Checksums.ps1" -Path $result.FullName | Out-Null
                $result
                break
            } finally {
                Remove-Item -LiteralPath $work -Recurse -Force
            }
        }
    }
}
