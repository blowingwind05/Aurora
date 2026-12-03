# SPDX-License-Identifier: GPL-3.0-only
#Requires -Version 7.3

param(
    [Parameter(Mandatory)][string] $CacheDirectory,
    [string] $VirtualDisplayDriverDirectory
)

$ErrorActionPreference = 'Stop'

$virtualDisplayFiles = @{
    'MttVDD.inf' = '550D211FE481E74DFE3F9D724ED78BE48B3A9113405965D683D9373E8D672F5D'
    'MttVDD.cat' = '08A0093FC9B2E32B287A6F8A77CA4DE0A31830D29FC33D2B13A918DC859468F6'
    'MttVDD.dll' = 'C9CA837F57A98FBD43BC416A7F535A95843626E7759EAF85CF0CD7CE334DBB05'
    'LICENSE.txt' = 'C2285C867DDC9B88F43B4F8FA2C77A9EEC66207166C1217B37353A2CCD62AC03'
}
if (-not $VirtualDisplayDriverDirectory) {
    $driverCache = $CacheDirectory
    $null = New-Item -ItemType Directory -Path $driverCache -Force
    $archive = Join-Path $driverCache 'VirtualDisplayDriver-x86.Driver.Only.zip'
    $license = Join-Path $driverCache 'LICENSE.txt'
    $downloads = @(
        @{
            Path = $archive
            Uri = 'https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/download/25.7.23/VirtualDisplayDriver-x86.Driver.Only.zip'
            Hash = 'E24210692B442B39AF763536330CE78B423F19342B7A7792C26DE3944E418B3A'
        },
        @{
            Path = $license
            Uri = 'https://raw.githubusercontent.com/VirtualDrivers/Virtual-Display-Driver/d437ebc9b44a14ce6e5cc9c8b7f6beb08d6faf77/LICENSE'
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
    $extracted = Join-Path $driverCache 'package-E2421069'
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
            throw "Use the exact MttVDD 25.7.23 package. Missing or unexpected file: $name."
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
