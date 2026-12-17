// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <shlobj.h>
#include <wtsapi32.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace Aurora::HostService {

inline constexpr wchar_t PrivateConfigAcl[] = L"O:SYD:P(A;;FA;;;SY)(A;;FA;;;BA)";
inline constexpr wchar_t Name[] = L"AuroraHostService";
inline constexpr wchar_t Directory[] = L"Aurora Host Service";
inline constexpr wchar_t WorkerArgument[] = L"--aurora-protected-worker";
inline constexpr wchar_t StopEvent[] = L"Global\\AuroraHostService.Stop.v1";
inline constexpr wchar_t CompanionReadyEvent[] = L"Global\\AuroraHostService.CompanionReady.v1";
inline constexpr wchar_t ReadyEvent[] = L"Global\\AuroraHostService.Ready.v1";

struct CloseHandleDeleter {
    void operator()(HANDLE value) const { CloseHandle(value); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

inline bool equal(std::wstring_view left, std::wstring_view right)
{
    return left.size() == right.size() &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                             static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

// Desktop selection and the Windows session lock flag answer different questions.
inline std::optional<bool> sessionLockFlag(const WTSINFOEXW* info, DWORD bytes, DWORD session)
{
    if (!info || bytes < sizeof(*info) || info->Level != 1) return std::nullopt;
    const auto& detail = info->Data.WTSInfoExLevel1;
    if (detail.SessionId != session || detail.SessionState != WTSActive) return std::nullopt;
    if (detail.SessionFlags == WTS_SESSIONSTATE_LOCK) return true;
    if (detail.SessionFlags == WTS_SESSIONSTATE_UNLOCK) return false;
    return std::nullopt;
}

inline std::optional<bool> readConsoleLockFlag(DWORD session)
{
    if (!session || session == MAXDWORD || session != WTSGetActiveConsoleSessionId()) return std::nullopt;
    LPWSTR buffer = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session, WTSSessionInfoEx, &buffer, &bytes))
        return std::nullopt;
    auto flag = sessionLockFlag(reinterpret_cast<const WTSINFOEXW*>(buffer), bytes, session);
    WTSFreeMemory(buffer);
    if (session != WTSGetActiveConsoleSessionId()) return std::nullopt;
    return flag;
}

inline std::filesystem::path knownDirectory(int id, const wchar_t* leaf = Directory)
{
    wchar_t path[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, id, nullptr, SHGFP_TYPE_CURRENT, path)))
        return {};
    return std::filesystem::path(path) / leaf;
}

inline std::filesystem::path binaryDirectory()
{
    return knownDirectory(CSIDL_PROGRAM_FILES);
}

inline std::filesystem::path profileDirectory()
{
    return knownDirectory(CSIDL_COMMON_APPDATA);
}

inline std::filesystem::path controlDirectory()
{
    return knownDirectory(CSIDL_COMMON_APPDATA, L"Aurora Host Control");
}

inline std::wstring modulePath()
{
    std::array<wchar_t, 1024> path{};
    const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    return length > 0 && length < path.size() ? std::wstring(path.data(), length) : std::wstring();
}

inline bool trustedOwner(PSID sid)
{
    return sid && (IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid));
}

inline std::optional<bool> ownTokenSystemStatus()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return std::nullopt;
    Handle owner(token);
    alignas(TOKEN_USER) std::array<unsigned char, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> user{};
    DWORD size = 0;
    if (!GetTokenInformation(owner.get(), TokenUser, user.data(), static_cast<DWORD>(user.size()), &size))
        return std::nullopt;
    return IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, WinLocalSystemSid) != FALSE;
}

inline bool ownTokenIsSystem()
{
    return ownTokenSystemStatus().value_or(false);
}

inline bool approvedAccess(PSID owner, PACL acl, DWORD writeRights, const std::wstring_view* readOnlyPrincipal)
{
    if (!trustedOwner(owner) || !acl)
        return false;
    for (WORD index = 0; index < acl->AceCount; ++index) {
        void* ace = nullptr;
        if (!GetAce(acl, index, &ace))
            return false;
        const auto* header = static_cast<ACE_HEADER*>(ace);
        if (header->AceType == ACCESS_DENIED_ACE_TYPE)
            continue;
        // A private profile must also create private children, including Sunshine-generated keys.
        if ((header->AceFlags & INHERIT_ONLY_ACE) && !(readOnlyPrincipal && readOnlyPrincipal->empty()))
            continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
            return false;
        auto* allow = static_cast<ACCESS_ALLOWED_ACE*>(ace);
        if (trustedOwner(&allow->SidStart))
            continue;
        if (allow->Mask & writeRights)
            return false;
        if (readOnlyPrincipal) {
            LPWSTR name = nullptr;
            if (readOnlyPrincipal->empty() || !ConvertSidToStringSidW(&allow->SidStart, &name))
                return false;
            const bool matches = equal(name, *readOnlyPrincipal);
            LocalFree(name);
            if (!matches)
                return false;
        }
    }
    return true;
}

inline bool administratorOwned(HANDLE handle, SE_OBJECT_TYPE type, DWORD writeRights,
                               const std::wstring_view* readOnlyPrincipal = nullptr)
{
    PSID owner = nullptr;
    PACL acl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(handle, type, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &owner, nullptr, &acl, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    const auto freeDescriptor = [](void* value) { LocalFree(value); };
    const std::unique_ptr<void, decltype(freeDescriptor)> security(descriptor, freeDescriptor);
    return approvedAccess(owner, acl, writeRights, readOnlyPrincipal);
}

inline bool protectedPath(const std::filesystem::path& path, bool directory,
                          const std::wstring_view* readOnlyPrincipal = nullptr)
{
    constexpr DWORD writeRights = GENERIC_WRITE | GENERIC_ALL | WRITE_DAC | WRITE_OWNER | DELETE |
        FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD;
    const DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0);
    const auto raw = CreateFileW(path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, flags, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
        return false;
    Handle object(raw);
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!GetFileInformationByHandleEx(object.get(), FileAttributeTagInfo, &info, sizeof(info)) ||
        (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        ((info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory)
        return false;
    return administratorOwned(object.get(), SE_FILE_OBJECT, writeRights, readOnlyPrincipal);
}

inline bool installedImage(std::wstring_view filename)
{
    const auto directory = binaryDirectory();
    const auto image = directory / filename;
    return !directory.empty() && equal(modulePath(), image.native()) &&
           protectedPath(directory, true) && protectedPath(image, false);
}

inline std::wstring readOwnerSid()
{
    const auto directory = profileDirectory();
    const auto path = directory / L"owner.sid";
    if (directory.empty() || !protectedPath(directory, true) || !protectedPath(path, false))
        return {};
    std::ifstream file(path, std::ios::binary);
    std::array<char, 185> content{};
    file.read(content.data(), static_cast<std::streamsize>(content.size()));
    if (!file.eof() || file.gcount() < 5)
        return {};
    std::string_view sid(content.data(), static_cast<std::size_t>(file.gcount()));
    while (!sid.empty() && (sid.back() == '\n' || sid.back() == '\r'))
        sid.remove_suffix(1);
    if (sid.substr(0, 2) != "S-" || sid.find_first_not_of("S-0123456789") != std::string_view::npos)
        return {};
    return {sid.begin(), sid.end()};
}

inline bool sessionOwnedBy(DWORD session, std::wstring_view sid)
{
    if (sid.empty() || session == 0 || session == MAXDWORD || session != WTSGetActiveConsoleSessionId())
        return false;
    HANDLE token = nullptr;
    if (!WTSQueryUserToken(session, &token))
        return false;
    Handle owner(token);
    alignas(TOKEN_USER) std::array<unsigned char, sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE> user{};
    DWORD size = 0;
    if (!GetTokenInformation(owner.get(), TokenUser, user.data(), static_cast<DWORD>(user.size()), &size))
        return false;
    LPWSTR name = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, &name))
        return false;
    const auto allowed = equal(name, sid);
    LocalFree(name);
    return allowed;
}

} // namespace Aurora::HostService
#endif
