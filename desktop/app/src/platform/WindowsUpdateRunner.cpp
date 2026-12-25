// SPDX-License-Identifier: GPL-3.0-only
// Temporary, unelevated handoff. Only Inno Setup requests elevation.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <bcrypt.h>
#include <string>
#include <vector>

namespace {
void logLaunchFailure(DWORD error)
{
    const auto message = "[aurora.update.handoff] CreateProcessW failed win32 " + std::to_string(error) + "\r\n";
    OutputDebugStringA(message.c_str());
    wchar_t path[32768]{};
    const auto length = GetEnvironmentVariableW(L"AURORA_DIAGNOSTICS_LOG", path, 32768);
    if (!length || length >= 32768) return;
    const auto log = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(log, message.data(), DWORD(message.size()), &written, nullptr);
    CloseHandle(log);
}

bool verified(HANDLE file, const wchar_t *expected)
{
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        return false;
    BCRYPT_HASH_HANDLE hash{};
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::vector<BYTE> buffer(128 * 1024);
    while (ok) {
        DWORD count = 0;
        ok = ReadFile(file, buffer.data(), DWORD(buffer.size()), &count, nullptr);
        if (!ok || !count) break;
        ok = BCryptHashData(hash, buffer.data(), count, 0) >= 0;
    }
    BYTE digest[32]{};
    ok = ok && BCryptFinishHash(hash, digest, sizeof digest, 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok || wcslen(expected) != 64) return false;
    constexpr wchar_t hex[] = L"0123456789abcdef";
    for (int i = 0; i < 32; ++i)
        if (expected[i*2] != hex[digest[i] >> 4] || expected[i*2+1] != hex[digest[i] & 15])
            return false;
    return true;
}

DWORD install(const std::wstring &dir, const std::wstring &package, const wchar_t *expected)
{
    const HANDLE lock = CreateFileW(package.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (lock == INVALID_HANDLE_VALUE) return ERROR_INVALID_DATA;
    DWORD result = ERROR_INVALID_DATA;
    if (verified(lock, expected)) {
        const auto options = L"/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /NOCLOSEAPPLICATIONS "
                             L"/NORESTARTAPPLICATIONS /DIR=\"" + dir + L"\"";
        SHELLEXECUTEINFOW info{sizeof info};
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
        info.lpFile = package.c_str();
        info.lpParameters = options.c_str();
        info.lpDirectory = dir.c_str();
        info.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&info)) {
            if (info.hProcess) {
                if (WaitForSingleObject(info.hProcess, INFINITE) == WAIT_OBJECT_0)
                    GetExitCodeProcess(info.hProcess, &result);
                CloseHandle(info.hProcess);
            }
        } else result = GetLastError();
    }
    CloseHandle(lock);
    return result;
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args || count != 5) return 2;
    const auto parent = OpenProcess(SYNCHRONIZE, FALSE, wcstoul(args[1], nullptr, 10));
    if (parent) {
        auto waited = WaitForSingleObject(parent, 60000);
        CloseHandle(parent);
        if (waited != WAIT_OBJECT_0) return 3;
    } else if (GetLastError() != ERROR_INVALID_PARAMETER) return 4;
    const std::wstring dir = args[2];
    wchar_t path[32768]{};
    const auto length = GetModuleFileNameW(nullptr, path, 32768);
    if (!length || length >= 32768) return 6;
    const std::wstring self(path, length);
    const auto folder = self.substr(0, self.find_last_of(L"\\/"));
    if (folder.find(L"\\Aurora-update-") == std::wstring::npos) return 7;
    const auto package = folder + L"\\AuroraSetup.exe";
    const auto status = install(dir, package, args[3]);
    DeleteFileW(package.c_str());
    // Code 42 means the installed tree did not match. Retry only the full
    // installer whose digest accompanied the original release, never another patch.
    SetEnvironmentVariableW(L"AURORA_UPDATE_RESULT", std::to_wstring(status).c_str());
    SetEnvironmentVariableW(L"AURORA_UPDATE_FULL", status == 42 && wcslen(args[4]) == 64 ? args[4] : nullptr);
    SetEnvironmentVariableW(L"AURORA_UPDATE_STAGE", folder.c_str());
    const auto launcher = dir + L"\\Aurora.exe";
    STARTUPINFOW startup{sizeof startup};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_SHOWNORMAL;
    PROCESS_INFORMATION child{};
    // Antivirus and the installer may briefly retain a lock after Setup exits.
    for (int attempt = 0; ; ++attempt) {
        if (CreateProcessW(launcher.c_str(), nullptr, nullptr, nullptr, FALSE, 0,
                           nullptr, dir.c_str(), &startup, &child)) {
            CloseHandle(child.hProcess);
            CloseHandle(child.hThread);
            LocalFree(args);
            return 0;
        }
        const DWORD error = GetLastError();
        if (attempt >= 10 || (error != ERROR_SHARING_VIOLATION && error != ERROR_ACCESS_DENIED &&
                              error != ERROR_LOCK_VIOLATION)) {
            logLaunchFailure(error);
            LocalFree(args);
            return 5;
        }
        Sleep(200);
    }
}
