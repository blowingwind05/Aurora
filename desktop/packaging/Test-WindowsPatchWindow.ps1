#Requires -Version 7.4
param([string] $Compiler = 'ISCC.exe')
$ErrorActionPreference = 'Stop'
. "$PSScriptRoot/WindowsPatchWindow.ps1"
$checksums = "$PSScriptRoot/Artifact-Checksums.ps1"
$root = [IO.Directory]::CreateTempSubdirectory('aurora-window-test-').FullName
$oldToken = $env:GH_TOKEN
$oldRepository = $env:GITHUB_REPOSITORY
$env:GITHUB_REPOSITORY = 'blowingwind05/Aurora'
$env:GH_TOKEN = 'offline-fixture'
$downloads = [Collections.Generic.List[string]]::new()
$requests = [Collections.Generic.List[string]]::new()
$workDirs = [Collections.Generic.List[string]]::new()
$fixtureSha = 'a' * 40

function Assert-Window($Condition, $Message) {
    if (!$Condition) { throw $Message }
}
function New-TestRun($Number) {
    $workflow = if ($Number -in 3,4) { 'prepare-release' } else { 'build-windows' }
    @{id=[long]$Number; head_repository=@{full_name=$env:GITHUB_REPOSITORY}; head_branch='main'
      head_sha=$fixtureSha; path=".github/workflows/$workflow.yml"; event='workflow_dispatch'; conclusion='success'}
}
function Invoke-WindowsApi([string] $Path, [string] $OutFile) {
    $requests.Add($Path)
    if ($Path -eq 'git/ref/tags/v1.0.2') { throw 'Deleted tag (404)' }
    switch -Regex ($Path) {
        '^git/ref/tags/v1\.0\.1$' { return @{object=@{type='tag';sha='b'*40}} }
        '^git/tags/b{40}$' { return @{object=@{type='commit';sha=$fixtureSha}} }
        '^actions/workflows/prepare-release\.yml/runs\?head_sha=a{40}&branch=main&event=workflow_dispatch&status=success&per_page=100$' {
            if ($fault -eq 'lookup') { throw 'Workflow unavailable' }
            $invalid = foreach ($field in 'path','event','head_branch','head_sha','conclusion') {
                $bad = New-TestRun 4
                $bad[$field] = 'unexpected'
                $bad
            }
            return @{workflow_runs=@($invalid) + @((New-TestRun 4))}
        }
        '^actions/workflows/build-windows.yml/runs\?head_sha=a{40}&' {
            $fork = New-TestRun 60
            $fork.head_repository.full_name = 'other/repo'
            $wrong = New-TestRun 61
            $wrong.head_sha = 'c'*40
            return @{workflow_runs=@($fork,$wrong,(New-TestRun 1))}
        }
        '^actions/runs/(\d+)$' {
            $run = New-TestRun $Matches[1]
            if ($fault -eq 'path') { $run.path = '.github/workflows/other.yml' }
            return $run
        }
        '^actions/runs/4/artifacts\?name=Aurora-Windows-x64-integrated$' { return @{total_count=0} }
        '^actions/runs/([1239])/artifacts\?name=Aurora-Windows-x64-integrated$' {
            $n = [int]$Matches[1]
            $owner = if ($fault -eq 'owner') { 99 } else { $n }
            if ($n -eq 9) { $n = 3 }
            $hash = (Get-FileHash "$root/$n.zip").Hash.ToLowerInvariant()
            if ($fault -eq 'archive') { $hash = '0'*64 }
            $item = @{id=$n;name='Aurora-Windows-x64-integrated';expired=($n -eq $expired)
                      workflow_run=@{id=$owner};digest="sha256:$hash"}
            return @{total_count=1;artifacts=@($item)}
        }
        '^actions/artifacts/([123])/zip$' {
            $n = $Matches[1]
            $downloads.Add($n)
            $workDirs.Add((Split-Path -Parent $OutFile))
            Copy-Item -LiteralPath "$root/$n.zip" -Destination $OutFile
            return
        }
        default { throw "Unexpected API path: $Path" }
    }
}
function Write-Stage($Dir, $Version) {
    $null = New-Item -ItemType Directory -Path "$Dir/Components/ViGEmBus" -Force
    'driver' | Set-Content "$Dir/Components/ViGEmBus/ViGEmBus_1.22.0_x64_x86_arm64.exe"
    $Version | Set-Content "$Dir/Aurora.exe"
    [IO.File]::WriteAllBytes("$Dir/shared.bin",$bytes)
    @{version=$Version;system='f'*64} | ConvertTo-Json | Set-Content "$Dir/AuroraWindows.json"
    & $checksums -Path $Dir | Out-Null
}
function New-TestBaseline($n) {
    $stage = "$root/stage$n"
    $dir = "$root/archive$n"
    $null = New-Item -ItemType Directory -Path "$dir/Aurora-0.8-source-integrated-setup"
    Write-Stage $stage "1.0.$n"
    $portable = "$dir/Aurora-Windows-x64-portable.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$portable)
    & $checksums -Path $portable | Out-Null
    $name = "Aurora-1.0.$n-Setup.exe"
    $file = "$dir/Aurora-0.8-source-integrated-setup/$name"
    "fixture-$n" | Set-Content $file
    $asset = @{name=$name;size=(Get-Item $file).Length;digest="sha256:$((Get-FileHash $file).Hash.ToLowerInvariant())"
        browser_download_url="https://github.com/$env:GITHUB_REPOSITORY/releases/download/v1.0.$n/$name"}
    [IO.Compression.ZipFile]::CreateFromDirectory($dir,"$root/$n.zip")
    $release = @{tag_name="v1.0.$n";assets=@($asset)}
    if ($n -ne 1) { $release.windows_run_id = $n }
    return $release
}
function Assert-Rejected($Release, $Pattern) {
    $dir = [IO.Directory]::CreateTempSubdirectory('aurora-reject-').FullName
    try {
        Expand-WindowsBaseline $Release 3 $dir
        throw 'Invalid baseline accepted'
    } catch { if ($_ -notmatch $Pattern) { throw } }
    finally { Remove-Item -LiteralPath $dir -Recurse -Force }
}
try {
    $live = @(Read-WindowsBaselines "$PSScriptRoot/../../updates/baselines.json")
    Write-Host "Checked repository baselines: $($live.Tag -join ', ')"
    $bytes = [byte[]]::new(2MB)
    [Random]::new(42).NextBytes($bytes)
    $target = "$root/target"
    Write-Stage $target '1.0.4'
    $manifest = "$root/baselines.json"
    @{releases=@((New-TestBaseline 3),(New-TestBaseline 2),(New-TestBaseline 1),@{tag_name='ignored'})} |
        ConvertTo-Json -Depth 8 | Set-Content $manifest
    $broken = Get-Content -Raw $manifest | ConvertFrom-Json -AsHashtable
    $broken.releases[1].Remove('assets')
    $broken | ConvertTo-Json -Depth 8 | Set-Content "$root/incomplete.json"
    $valid = @(Read-WindowsBaselines "$root/incomplete.json")
    Assert-Window (($valid.Tag -join ',') -eq 'v1.0.3,v1.0.1') 'Missing asset blocked a neighbor'
    $broken.releases[0] = $null
    $broken | ConvertTo-Json -Depth 8 | Set-Content "$root/incomplete.json"
    $valid = @(Read-WindowsBaselines "$root/incomplete.json" '9')
    Assert-Window ($valid.Count -eq 1 -and !$valid[0].RunId) 'Manual override moved to a different slot'
    $parsed = @(Read-WindowsBaselines $manifest '9')
    Assert-Window (($parsed.RunId -join ',') -eq '9,2,') 'Incorrect override or window limit'
    Assert-Window ((@(Find-WindowsRuns $parsed[2]) -join ',') -eq '4,1') 'Expected only trusted dispatches for the tag'
    $fault = 'lookup'
    Assert-Window ((@(Find-WindowsRuns $parsed[2]) -join ',') -eq '1') 'Caller lookup blocked standalone'
    $fault = 'path'
    Assert-Window (@(Find-WindowsRuns $parsed[0]).Count -eq 0) 'Untrusted explicit run accepted'
    $fault = ''
    "  Result := '';" | Set-Content "$root/stub.iss"
    'privacy' | Set-Content "$root/AuroraPrivacyOverlay.exe"
    $defines = @("/DAuroraSourceDir=$target","/DAuroraIcon=$PSScriptRoot/../Assets/Aurora.ico",
        '/DAuroraVersion=1.0.4',"/DAuroraPrivacyOverlay=$root/AuroraPrivacyOverlay.exe",
        "/DAuroraPrivacyOverlaySha256=$((Get-FileHash "$root/AuroraPrivacyOverlay.exe").Hash)",
        "/DAuroraPrivacyCommandInclude=$root/stub.iss","/DAuroraHostServiceCommandInclude=$root/stub.iss")
    & $Compiler /Q @defines "/O$root" "$PSScriptRoot/AuroraSetup.iss"
    if ($LASTEXITCODE) { throw 'Fixture Setup compilation failed.' }
    $setup = "$root/Aurora-1.0.4-Setup.exe"
    & $checksums -Path $setup | Out-Null
    $context = @{Target=$target;Setup=$setup;Compiler=$Compiler;Defines=$defines} |
        ConvertTo-Json | ConvertFrom-Json -AsHashtable
    $patches = @(Invoke-WindowsPatchWindow @context -Manifest $manifest)
    Assert-Window (($downloads -join ',') -eq '3,2,1' -and $patches.Count -eq 3) 'Expected three direct patches'
    Assert-Window ($requests.Contains('actions/runs/4/artifacts?name=Aurora-Windows-x64-integrated')) 'Missing caller artifact fallback'
    Assert-Window (($workDirs | Sort-Object -Unique).Count -eq 3) 'Patch work was shared'
    foreach ($n in 3,2,1) {
        $file = "$root/Aurora-1.0.$n-to-1.0.4-Patch.exe"
        & $checksums -Path $file -Verify
        Remove-Item -LiteralPath $file,"$file.sha256"
    }
    $downloads.Clear()
    $requests.Clear()
    $expired = 2
    $patches = @(Invoke-WindowsPatchWindow @context -Manifest $manifest -BaseRunId 9)
    Assert-Window ($requests[0] -eq 'actions/runs/9' -and ($downloads -join ',') -eq '3,1' -and $patches.Count -eq 2) 'Expired run blocked a neighbor'
    'stale' | Set-Content "$root/Aurora-1.0.2-to-1.0.4-Patch.exe"
    Copy-WindowsReleaseFiles -Setup $setup -Patches $patches -Destination "$root/release"
    $expected = foreach ($file in @($setup) + $patches.FullName) {
        $leaf = Split-Path -Leaf $file
        $leaf
        "$leaf.sha256"
    }
    Assert-Window (!(Compare-Object $expected (Get-ChildItem "$root/release" -Name))) 'Unexpected release files'
    Copy-WindowsReleaseFiles -Setup $setup -Patches @() -Destination "$root/full-only"
    Assert-Window (@(Get-ChildItem "$root/full-only").Count -eq 2) 'Expected Setup and checksum only'
    Remove-Item -LiteralPath "$root/Aurora-1.0.2-to-1.0.4-Patch.exe"
    foreach ($patch in $patches) { Remove-Item -LiteralPath $patch.FullName, "$($patch.FullName).sha256" }
    $downloads.Clear()
    $requests.Clear()
    $missing = Get-Content -Raw $manifest | ConvertFrom-Json -AsHashtable
    $missing.releases[1].Remove('windows_run_id')
    $missing | ConvertTo-Json -Depth 8 | Set-Content "$root/deleted-tag.json"
    $patches = @(Invoke-WindowsPatchWindow @context -Manifest "$root/deleted-tag.json")
    Assert-Window ($requests.Contains('git/ref/tags/v1.0.2') -and ($downloads -join ',') -eq '3,1' -and $patches.Count -eq 2) 'Deleted tag blocked a neighbor'
    foreach ($dir in $workDirs) { Assert-Window (!(Test-Path $dir)) 'Leaked patch directory' }
    $fault = 'owner'
    Assert-Rejected $parsed[0] 'Expired or invalid Windows artifact'
    $fault = 'archive'
    Assert-Rejected $parsed[0] 'Artifact digest mismatch'
    $fault = ''
    $parsed[0].Version = '1.0.2'
    Assert-Rejected $parsed[0] 'Portable version mismatch'
    $parsed[0].Version = '1.0.3'
    $parsed[0].Asset.digest = 'sha256:' + '0'*64
    Assert-Rejected $parsed[0] 'Setup does not match'
    'bad' | Set-Content "$root/archive3/Aurora-Windows-x64-portable.zip.sha256"
    Remove-Item -LiteralPath "$root/3.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory("$root/archive3","$root/3.zip")
    Assert-Rejected @(Read-WindowsBaselines $manifest)[0] 'manifest mismatch'
    $context.Setup = "$root/stub.iss"
    $oversize = @(Invoke-WindowsPatchWindow @context -LocalBase "$root/stage2")
    Assert-Window (!$oversize -and !(Test-Path "$root/Aurora-1.0.2-to-1.0.4-Patch.exe*")) 'Oversized patch escaped'
    Write-Host 'Windows patch window tests passed.'
} finally {
    $env:GH_TOKEN = $oldToken
    $env:GITHUB_REPOSITORY = $oldRepository
    Remove-Item -LiteralPath $root -Recurse -Force
}
