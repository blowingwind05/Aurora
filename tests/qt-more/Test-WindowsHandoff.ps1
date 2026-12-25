#Requires -Version 7.3
# SPDX-License-Identifier: GPL-3.0-only
# Run in an MSVC developer shell. Never runs a real installer or requests elevation.
param([Parameter(Mandatory)][string]$Runner)
$ErrorActionPreference = 'Stop'
$Runner = (Resolve-Path $Runner).Path
$root = Join-Path $PSScriptRoot "../../desktop/obj/update-validation/Aurora-update-$([guid]::NewGuid().ToString('N'))"
$root = (New-Item -ItemType Directory $root).FullName
Push-Location $root
try {
    @'
#include <windows.h>
#include <fstream>
#include <string>
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (wcsstr(GetCommandLineW(), L"/VERYSILENT")) {
        std::ofstream("called") << "yes";
        return GetFileAttributesW(L"mismatch") != INVALID_FILE_ATTRIBUTES ? 42 : 0;
    }
    STARTUPINFOW startup{};
    GetStartupInfoW(&startup);
    if (!(startup.dwFlags & STARTF_USESHOWWINDOW) || startup.wShowWindow != SW_SHOWNORMAL)
        return 8;
    char result[100]{}, fallback[100]{};
    GetEnvironmentVariableA("AURORA_UPDATE_RESULT", result, 100);
    GetEnvironmentVariableA("AURORA_UPDATE_FULL", fallback, 100);
    std::ofstream("result") << result << ":" << fallback;
    return 0;
}
'@ | Set-Content 'fixture.cpp' -Encoding ascii
    & cl.exe /nologo /EHsc /MT /std:c++17 fixture.cpp /Fe:Aurora.exe /link /SUBSYSTEM:WINDOWS
    if ($LASTEXITCODE) { throw 'Fixture failed to build.' }
    Copy-Item $Runner Restart.exe
    $good = (Get-FileHash Aurora.exe).Hash.ToLowerInvariant()
    $full = 'a' * 64
    foreach ($case in 'success','invalid','locked','mismatch') {
        Remove-Item -LiteralPath 'called','result' -ErrorAction SilentlyContinue
        if ($case -eq 'mismatch') { New-Item -ItemType File mismatch | Out-Null }
        Copy-Item Aurora.exe AuroraSetup.exe
        $expected = if ($case -eq 'invalid') { '0' * 64 } else { $good }
        if ($case -eq 'locked') {
            $lock = [IO.File]::Open("$root/Aurora.exe", 'Open', 'ReadWrite', 'None')
        }
        try {
            $p = Start-Process -WindowStyle Hidden -FilePath "$root/Restart.exe" -ArgumentList "4294967291 `"$root`" $expected $full" -PassThru
            if ($case -eq 'locked') { Start-Sleep -Milliseconds 700 }
        } finally { if ($case -eq 'locked') { $lock.Dispose() } }
        if (!$p.WaitForExit(10000) -or $p.ExitCode) { throw "Runner failure: $case" }
        for ($i=0; $i -lt 100 -and !(Test-Path result); $i++) { Start-Sleep -Milliseconds 50 }
        $value = Get-Content result -Raw
        if ((Test-Path AuroraSetup.exe) -or ((Test-Path called) -eq ($case -eq 'invalid'))) { throw "Unexpected installer execution: $case" }
        $want = switch ($case) { locked {'0:'} success {'0:'} invalid {'13:'} mismatch {"42:$full"} }
        if ($want -ne $value) { throw "Expected $want, got $value" }
        Write-Output "PASS $case"
    }
} finally { Pop-Location }
