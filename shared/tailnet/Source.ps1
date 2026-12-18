# SPDX-License-Identifier: GPL-3.0-only
# Both entry points compile into a package in the same pinned Tailscale module.
$version = '1.104.7'
$commit = 'cbc74fe48ef1b1649f69a4d9a602319427e25102'

function Copy-AuroraTailnetSources([string] $PlatformDirectory, [string] $Destination) {
    foreach ($directory in @($PSScriptRoot, $PlatformDirectory)) {
        Get-ChildItem -LiteralPath $directory -Filter '*.go' -File | ForEach-Object {
            $target = Join-Path $Destination $_.Name
            if (Test-Path -LiteralPath $target) { throw "Duplicate Tailnet source: $($_.Name)" }
            Copy-Item -LiteralPath $_.FullName -Destination $target
        }
    }
}
