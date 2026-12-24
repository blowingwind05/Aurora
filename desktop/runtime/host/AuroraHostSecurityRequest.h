// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AuroraHostServiceSecurity.h"

namespace Aurora::HostService {
inline std::wstring securityEventName(DWORD pid, const wchar_t* kind)
{
    return L"Global\\AuroraHostService.Security.v1." + std::to_wstring(pid) + L"." + kind;
}

inline bool serviceSasAllowed()
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    return RegGetValueW(HKEY_LOCAL_MACHINE,
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System",
        L"SoftwareSASGeneration", RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
        nullptr, &value, &size) == ERROR_SUCCESS && size == sizeof(value) &&
        (value == 1 || value == 3);
}
} // namespace Aurora::HostService
