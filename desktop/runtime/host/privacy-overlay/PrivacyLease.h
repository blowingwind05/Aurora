// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <windows.h>

#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace aurora::privacy {

struct CloseHandleOnExit {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleOnExit>;

struct Arguments {
    DWORD hostPid;
    std::wstring prefix;

    static std::optional<Arguments> parse(int argc, wchar_t *const *argv)
    {
        if (argc != 4 || std::wstring_view(argv[1]) != L"--aurora-session") return {};
        const std::wstring_view pidText(argv[2]);
        if (pidText.empty() || pidText.size() > 10) return {};
        DWORD pid = 0;
        for (const wchar_t c : pidText) {
            if (c < L'0' || c > L'9') return {};
            const auto digit = static_cast<DWORD>(c - L'0');
            if (pid > ((std::numeric_limits<DWORD>::max)() - digit) / 10) return {};
            pid = pid * 10 + digit;
        }
        if (!pid) return {};

        // AuroraHostPrivacyOverlay.h supplies this namespace and a brace-free GUID.
        constexpr std::wstring_view leaseNamespace = L"Local\\Aurora.Privacy.";
        const std::wstring_view prefix(argv[3]);
        if (prefix.size() != leaseNamespace.size() + 36 ||
            prefix.substr(0, leaseNamespace.size()) != leaseNamespace) {
            return {};
        }
        const auto guid = prefix.substr(leaseNamespace.size());
        for (std::size_t i = 0; i < guid.size(); ++i) {
            const auto c = guid[i];
            if (i == 8 || i == 13 || i == 18 || i == 23) {
                if (c != L'-') return {};
            } else if (!((c >= L'0' && c <= L'9') ||
                         (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'))) {
                return {};
            }
        }
        return Arguments{pid, std::wstring(prefix)};
    }
};

inline Handle queryToken(HANDLE process) noexcept
{
    HANDLE token = nullptr;
    return OpenProcessToken(process, TOKEN_QUERY, &token) ? Handle(token) : Handle{};
}

inline bool isUnelevatedUiAccess(HANDLE token) noexcept
{
    DWORD uiAccess = 0;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    return token &&
        GetTokenInformation(token, TokenUIAccess, &uiAccess, sizeof uiAccess, &size) && uiAccess == 1 &&
        GetTokenInformation(token, TokenElevation, &elevation, sizeof elevation, &size) &&
        !elevation.TokenIsElevated;
}

inline bool sameUserSession(HANDLE left, HANDLE right) noexcept
{
    constexpr DWORD capacity = sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE;
    alignas(TOKEN_USER) BYTE leftBuffer[capacity]{};
    alignas(TOKEN_USER) BYTE rightBuffer[capacity]{};
    DWORD size = 0;
    DWORD leftSession = 0;
    DWORD rightSession = 0;
    if (!left || !right ||
        !GetTokenInformation(left, TokenSessionId, &leftSession, sizeof leftSession, &size) ||
        !GetTokenInformation(right, TokenSessionId, &rightSession, sizeof rightSession, &size) ||
        leftSession == 0 || leftSession != rightSession ||
        !GetTokenInformation(left, TokenUser, leftBuffer, capacity, &size) ||
        !GetTokenInformation(right, TokenUser, rightBuffer, capacity, &size)) {
        return false;
    }
    return EqualSid(reinterpret_cast<const TOKEN_USER *>(leftBuffer)->User.Sid,
                    reinterpret_cast<const TOKEN_USER *>(rightBuffer)->User.Sid) != FALSE;
}

inline bool isSameSessionHost(HANDLE host, HANDLE ownToken)
{
    if (!host || !sameUserSession(ownToken, queryToken(host).get())) return false;
    // A portable host may live anywhere. Compare the OS-reported image name,
    // using the same process handle that will be monitored for exit.
    std::wstring path(32768, L'\0');
    auto size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(host, 0, path.data(), &size)) return false;
    const std::wstring_view image(path.data(), size);
    const auto separator = image.find_last_of(L"\\/");
    constexpr std::wstring_view hostName = L"AuroraHost.exe";
    const auto name = image.substr(separator == std::wstring_view::npos ? 0 : separator + 1);
    return name.size() == hostName.size() &&
        CompareStringOrdinal(name.data(), static_cast<int>(name.size()),
                             hostName.data(), static_cast<int>(hostName.size()), TRUE) == CSTR_EQUAL;
}

class Lease {
public:
    ~Lease()
    {
        if (accepted_) reportLost();
    }

    bool open(const Arguments &args, HANDLE ownToken)
    {
        host_.reset(OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, args.hostPid));
        if (!isSameSessionHost(host_.get(), ownToken)) return false;

        stop_.reset(OpenEventW(SYNCHRONIZE, FALSE, (args.prefix + L".stop").c_str()));
        constexpr DWORD notificationAccess = EVENT_MODIFY_STATE | SYNCHRONIZE;
        ready_.reset(OpenEventW(notificationAccess, FALSE, (args.prefix + L".ready").c_str()));
        lost_.reset(OpenEventW(notificationAccess, FALSE, (args.prefix + L".lost").c_str()));
        hotkeyUnavailable_.reset(OpenEventW(EVENT_MODIFY_STATE, FALSE, (args.prefix + L".hotkey-unavailable").c_str()));
        if (!ready_ || !lost_ || !running()) return false;

        // Keep a second launch for this lease from signaling .lost for the
        // curtain already using it. The marker disappears when this helper exits.
        const auto marker = args.prefix + L".overlay";
        SetLastError(ERROR_SUCCESS);
        instance_.reset(CreateMutexW(nullptr, FALSE, marker.c_str()));
        if (!instance_ || GetLastError() == ERROR_ALREADY_EXISTS ||
            WaitForSingleObject(ready_.get(), 0) != WAIT_TIMEOUT ||
            WaitForSingleObject(lost_.get(), 0) != WAIT_TIMEOUT) {
            return false;
        }
        accepted_ = true;
        return true;
    }

    std::array<HANDLE, 2> stopHandles() const noexcept { return {host_.get(), stop_.get()}; }

    bool running() const noexcept
    {
        const auto handles = stopHandles();
        return host_ && stop_ &&
            WaitForMultipleObjects(static_cast<DWORD>(handles.size()), handles.data(), FALSE, 0) == WAIT_TIMEOUT;
    }

    bool reportReady() const noexcept
    {
        return running() && WaitForSingleObject(lost_.get(), 0) == WAIT_TIMEOUT && SetEvent(ready_.get());
    }

    bool reportLost() noexcept
    {
        if (!reportedLost_) reportedLost_ = SetEvent(lost_.get()) != FALSE;
        return reportedLost_;
    }

    void reportHotkeyUnavailable() const noexcept
    {
        if (hotkeyUnavailable_) SetEvent(hotkeyUnavailable_.get());
    }

private:
    Handle host_;
    Handle stop_;
    Handle ready_;
    Handle lost_;
    Handle hotkeyUnavailable_;
    Handle instance_;
    bool accepted_ = false;
    bool reportedLost_ = false;
};

} // namespace aurora::privacy
