# SPDX-License-Identifier: GPL-3.0-only
#Requires -Version 7.3

param(
    [Parameter(Mandatory)][string] $CacheDirectory,
    [string] $VirtualDisplayDriverDirectory
)

$ErrorActionPreference = 'Stop'

$virtualDisplayFiles = @{
    'MttVDD.inf' = '2CB2BBF71A3174BC37E5E12BE245EB8B767B6B3AAC0AB2B36DA55CCC61F943B9'
    'MttVDD.cat' = 'EE3501E3120210E16CF198B57CAC55B23F4AD41A58F597199D99C47D6A5F5AC8'
    'MttVDD.dll' = 'B0E39E6EA01171F1DCA7B047D09100400F40883CE6A4FE1B37EB80AC095D7828'
    'LICENSE.txt' = 'C2285C867DDC9B88F43B4F8FA2C77A9EEC66207166C1217B37353A2CCD62AC03'
}
if (-not $VirtualDisplayDriverDirectory) {
    $driverCache = $CacheDirectory
    $null = New-Item -ItemType Directory -Path $driverCache -Force
    $archive = Join-Path $driverCache 'VirtualDisplayDriver-x64.Driver.Only.zip'
    $license = Join-Path $driverCache 'LICENSE.txt'
    $downloads = @(
        @{
            Path = $archive
            Uri = 'https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/26.12.3/VirtualDisplayDriver-x64.Driver.Only.zip'
            Hash = '9238068C6288E05445381E7BFB111D71E1A554D44F5F9293D5156D181C83C066'
        },
        @{
            Path = $license
            Uri = 'https://raw.githubusercontent.com/VirtualDrivers/Virtual-Display-Driver/baae153a41ab5f2fae47a29268456116ecc12599/LICENSE'
            Hash = $virtualDisplayFiles['LICENSE.txt']
        }
    )
    foreach ($download in $downloads) {
        if ((Test-Path -LiteralPath $download.Path -PathType Leaf) -and
            (Get-FileHash -LiteralPath $download.Path -Algorithm SHA256).Hash -eq $download.Hash) { continue }
        $temporary = $download.Path + '.' + [Guid]::NewGuid().ToString('N') + '.download'
        try {
            Invoke-WebRequest -UseBasicParsing -Uri $download.Uri -OutFile $temporary -TimeoutSec 90
            if ((Get-FileHash -LiteralPath $temporary -Algorithm SHA256).Hash -ne $download.Hash) {
                throw "The MttVDD download failed SHA-256 verification: $($download.Uri)"
            }
            Move-Item -LiteralPath $temporary -Destination $download.Path -Force
        } finally {
            if (Test-Path -LiteralPath $temporary -PathType Leaf) { Remove-Item -LiteralPath $temporary }
        }
    }
    $extracted = Join-Path $driverCache 'package-9238068C'
    Expand-Archive -LiteralPath $archive -DestinationPath $extracted -Force
    $driverInf = @(Get-ChildItem -LiteralPath $extracted -File -Recurse -Filter MttVDD.inf)
    if ($driverInf.Count -ne 1) { throw 'The pinned MttVDD archive must contain one driver INF.' }
    $VirtualDisplayDriverDirectory = $driverInf[0].DirectoryName
    Copy-Item -LiteralPath $license -Destination $VirtualDisplayDriverDirectory -Force
}
if ($VirtualDisplayDriverDirectory) {
    $VirtualDisplayDriverDirectory = (Resolve-Path -LiteralPath $VirtualDisplayDriverDirectory).Path
    foreach ($name in $virtualDisplayFiles.Keys) {
        $path = Join-Path $VirtualDisplayDriverDirectory $name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or
            (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $virtualDisplayFiles[$name]) {
            throw "Use the exact MttVDD 26.12.3 package. Missing or unexpected file: $name."
        }
    }
    $catalogPath = Join-Path $VirtualDisplayDriverDirectory 'MttVDD.cat'
    $catalog = Get-AuthenticodeSignature -LiteralPath $catalogPath
    if ($catalog.Status -ne 'Valid' -or
        $catalog.SignerCertificate.Thumbprint -ne '3CF8CF26D8BA266C3A483AB7D26D4A818E317D76') {
        throw 'MttVDD must have the pinned SignPath Foundation publisher certificate.'
    }
    $signTool = (Get-Command signtool.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1).Source
    if (-not $signTool -and $env:WindowsSdkVerBinPath) {
        $signTool = Join-Path $env:WindowsSdkVerBinPath 'x64/signtool.exe'
    }
    if (-not $signTool -or -not (Test-Path -LiteralPath $signTool -PathType Leaf)) {
        throw 'The Windows SDK SignTool is required to verify the virtual display driver package.'
    }
    foreach ($name in 'MttVDD.inf', 'MttVDD.dll') {
        & $signTool verify /pa /c $catalogPath (Join-Path $VirtualDisplayDriverDirectory $name) | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "$name failed Windows driver catalog verification." }
    }
}

[pscustomobject]@{
    Directory = $VirtualDisplayDriverDirectory
    FileNames = $virtualDisplayFiles.Keys
}
