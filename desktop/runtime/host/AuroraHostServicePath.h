// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <string>
#include <string_view>

namespace Aurora::HostService {

// Both generations register a quoted, absolute executable path without arguments.
// Read the machine service configuration, never a per-user setting or working directory.
inline std::wstring directoryFromImage(std::wstring_view image)
{
    constexpr std::wstring_view suffix = L"\\AuroraHostService.exe\"";
    if (image.size() <= suffix.size() + 4 || image.front() != L'"' ||
        image[2] != L':' || image[3] != L'\\' || image.find(L'"', 1) != image.size() - 1 ||
        image.find_first_of(L"%/") != image.npos || image.find(L':', 3) != image.npos ||
        image.find(L"\\..\\") != image.npos || image.find(L"\\.\\") != image.npos ||
        image.find(L'\0') != image.npos ||
        CompareStringOrdinal(image.data() + image.size() - suffix.size(), int(suffix.size()),
                             suffix.data(), int(suffix.size()), TRUE) != CSTR_EQUAL)
        return {};
    return std::wstring(image.substr(1, image.size() - suffix.size() - 1));
}

inline std::wstring registeredDirectory()
{
    wchar_t path[1024]{};
    DWORD bytes = sizeof(path);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\AuroraHostService",
                     L"ImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND,
                     nullptr, path, &bytes) != ERROR_SUCCESS || bytes < sizeof(wchar_t))
        return {};
    return directoryFromImage({path, bytes / sizeof(wchar_t) - 1});
}

} // namespace Aurora::HostService
#endif
