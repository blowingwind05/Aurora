# SPDX-License-Identifier: GPL-3.0-only
# Both entry points compile into a package in the same pinned Tailscale module.
$version = '1.104.7'
$commit = 'cbc74fe48ef1b1649f69a4d9a602319427e25102'

function Initialize-AuroraTailnetSource([string] $LocalRoot, [string] $SourceDirectory, [string] $Destination) {
    if (!$SourceDirectory -and (Test-Path -LiteralPath "$LocalRoot/deps/tailscale/.git")) {
        $SourceDirectory = "$LocalRoot/deps/tailscale"
    }
    $hooks = Join-Path (Split-Path -Parent $Destination) 'no-hooks'
    $options = @('-c', 'credential.helper=', '-c', "core.hooksPath=$hooks")
    $lock = $null
    try {
        if ($SourceDirectory) {
            $origin = (Resolve-Path -LiteralPath $SourceDirectory).Path
        } else {
            $origin = Join-Path $LocalRoot 'cache/tailscale.git'
            $null = [IO.Directory]::CreateDirectory((Split-Path -Parent $origin))
            # Serialize cold starts and keep local clones clear of concurrent fetches.
            $deadline = [DateTime]::UtcNow.AddMinutes(5)
            while (!$lock) {
                try { $lock = [IO.File]::Open("$origin.lock", 'OpenOrCreate', 'ReadWrite', 'None') }
                catch [IO.IOException] {
                    if ([DateTime]::UtcNow -ge $deadline) { throw }
                    Start-Sleep -Milliseconds 200
                }
            }
            if (!(Test-Path -LiteralPath "$origin/HEAD")) {
                & git @options init --quiet --bare --initial-branch="pin-$commit" $origin
                if ($LASTEXITCODE) { throw 'Could not initialize Tailscale cache.' }
            }
            $cached = & git @options --git-dir=$origin rev-parse --verify --quiet "$commit^{commit}"
            if ($cached -cne $commit) {
                Write-Host "Caching Tailscale $version ($commit)"
                & git @options --git-dir=$origin fetch --quiet --depth=1 --no-tags https://github.com/tailscale/tailscale.git "+${commit}:refs/heads/pin-$commit"
                if ($LASTEXITCODE) { throw 'Could not fetch pinned Tailscale source.' }
            }
        }
        & git @options clone --quiet --no-checkout --no-hardlinks -- $origin $Destination
        if ($LASTEXITCODE) { throw 'Could not clone local Tailscale source.' }
    } finally {
        if ($lock) { $lock.Dispose() }
    }
    & git @options -C $Destination -c core.longpaths=true -c core.autocrlf=false checkout --detach --quiet $commit
    if ($LASTEXITCODE -ne 0 -or (& git -C $Destination rev-parse HEAD) -cne $commit) {
        throw 'Unexpected Tailscale revision.'
    }
}

function Copy-AuroraTailnetSources([string] $PlatformDirectory, [string] $Destination) {
    foreach ($directory in @($PSScriptRoot, $PlatformDirectory)) {
        Get-ChildItem -LiteralPath $directory -Filter '*.go' -File | ForEach-Object {
            $target = Join-Path $Destination $_.Name
            if (Test-Path -LiteralPath $target) { throw "Duplicate Tailnet source: $($_.Name)" }
            Copy-Item -LiteralPath $_.FullName -Destination $target
        }
    }
}
