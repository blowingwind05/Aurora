// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#ifdef _WIN32
#include "AuroraHostPrivacyImage.h"
#include "aurora_privacy_appearance.h"

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <memory>
#include <string>
#include <thread>

namespace aurora::host {

inline std::filesystem::path privacy_uiaccess_executable(const std::filesystem::path &programFiles,
                                                         const std::filesystem::path &profile)
{
    if (programFiles.empty() || profile.empty()) return {};
    std::error_code error;
    if (std::filesystem::is_regular_file(profile / L"privacy-uiaccess-test", error)) {
        const auto test = programFiles / L"Aurora Developer" / L"AuroraPrivacyOverlay.exe";
        if (std::filesystem::is_regular_file(test, error)) return test;
    }
    // Keep standalone and installed overlays independent during rolling upgrades.
    for (const auto* relative : {L"Aurora\\Privacy", L"Aurora Privacy",
                                 L"Aurora\\Privacy Add-on", L"Aurora Privacy Add-on"}) {
        const auto file = programFiles / relative / L"AuroraPrivacyOverlay.exe";
        if (std::filesystem::is_regular_file(file, error)) return file;
    }
    return {};
}

inline std::filesystem::path privacy_uiaccess_executable(const std::filesystem::path &profile)
{
    PWSTR programFiles = nullptr;
    const HRESULT result = SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles);
    const auto freeFolder = std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)>(programFiles, CoTaskMemFree);
    return SUCCEEDED(result) && programFiles ? privacy_uiaccess_executable(programFiles, profile) : std::filesystem::path{};
}

inline bool privacy_uiaccess_requested(const std::filesystem::path &profile)
{
    return !privacy_uiaccess_executable(profile).empty();
}

// Keep one immutable APIM snapshot in flight. The helper closes its
// read-only view before acknowledging, so the next snapshot can change size.
class PrivacyArtworkPublisher {
public:
    void prepare(const std::wstring &prefix)
    {
        changed_ = event(prefix + L".image-changed");
        consumed_ = event(prefix + L".image-consumed");
    }

    ~PrivacyArtworkPublisher()
    {
        if (worker_.joinable()) {
            SetEvent(cancel_.get());
            worker_.join();
        }
    }

    void start(const std::filesystem::path &profile, const std::wstring &prefix,
               std::optional<PrivacyScreensaverImage> initial)
    {
        // Only new helpers acknowledge the startup snapshot before .ready.
        if (!changed_ || !consumed_ || WaitForSingleObject(consumed_.get(), 0) != WAIT_OBJECT_0) return;
        requested_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        cancel_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!cancel_ || !requested_) return;
        try {
            worker_ = std::thread([this, profile, name = prefix + L".image",
                                   image = std::move(initial)]() mutable {
                while (wait(requested_.get())) {
                    try {
                        if (!privacy_appearance::load_curtain_image(profile, image) || !image) continue;
                        const auto mapping = image->share(name);
                        if (!mapping || !SetEvent(changed_.get())) continue;
                        if (!wait(consumed_.get())) break;
                    } catch (const std::exception &) {
                        // Keep coverage and allow later updates after a failed load.
                    }
                }
            });
        } catch (const std::exception &) {
            // Live updates are optional. Keep the already verified curtain.
        }
    }

    bool request() const noexcept
    {
        return worker_.joinable() && SetEvent(requested_.get());
    }

private:
    static PrivacyImageMapping event(const std::wstring &name)
    {
        SetLastError(ERROR_SUCCESS);
        PrivacyImageMapping handle(CreateEventW(nullptr, FALSE, FALSE, name.c_str()));
        if (GetLastError() == ERROR_ALREADY_EXISTS) return {};
        return handle;
    }

    bool wait(HANDLE signal) const noexcept
    {
        const HANDLE handles[]{cancel_.get(), signal};
        return WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1;
    }

    PrivacyImageMapping changed_, consumed_, requested_, cancel_;
    std::thread worker_;
};

class PrivacyTestOverlay {
    struct CloseHandleOnExit {
        void operator()(HANDLE handle) const { CloseHandle(handle); }
    };
    using Handle = std::unique_ptr<void, CloseHandleOnExit>;

public:
    ~PrivacyTestOverlay()
    {
        if (stop_) {
            SetEvent(stop_.get());
        }
        if (process_ && WaitForSingleObject(process_.get(), 1500) == WAIT_TIMEOUT) {
            TerminateProcess(process_.get(), 1);
        }
    }

    /**
     * @brief Start the installed UIAccess overlay and optionally share the host's opaque artwork.
     * @param profile The active Aurora host profile.
     * @return An overlay that passed the existing token and readiness checks.
     */
    static std::unique_ptr<PrivacyTestOverlay> start(const std::filesystem::path &profile)
    {
        const auto executable = privacy_uiaccess_executable(profile);
        if (executable.empty()) {
            return {};
        }

        GUID id{};
        wchar_t guidText[39]{};
        if (FAILED(CoCreateGuid(&id)) || StringFromGUID2(id, guidText, 39) != 39) {
            return {};
        }
        const std::wstring prefix = L"Local\\Aurora.Privacy." + std::wstring(guidText + 1, 36);
        auto overlay = std::make_unique<PrivacyTestOverlay>();
        overlay->ready_ = makeEvent(prefix + L".ready");
        overlay->stop_ = makeEvent(prefix + L".stop");
        overlay->lost_ = makeEvent(prefix + L".lost");
        overlay->hotkeyUnavailable_ = makeEvent(prefix + L".hotkey-unavailable");
        if (!overlay->ready_ || !overlay->stop_ || !overlay->lost_) {
            return {};
        }

        overlay->publisher_.prepare(prefix);
        std::optional<PrivacyScreensaverImage> image;
        PrivacyImageMapping startup;
        if (privacy_appearance::load_curtain_image(profile, image) && image) {
            startup = image->share(prefix + L".image");
        }

        const auto installDirectory = executable.parent_path();
        const auto args = L"--aurora-session " + std::to_wstring(GetCurrentProcessId()) + L" " + prefix;
        SHELLEXECUTEINFOW launch{};
        launch.cbSize = sizeof launch;
        launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        launch.lpVerb = L"open";
        launch.lpFile = executable.c_str();
        launch.lpParameters = args.c_str();
        launch.lpDirectory = installDirectory.c_str();
        launch.nShow = SW_SHOWNOACTIVATE;
        const auto apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE) {
            return {};
        }
        const BOOL started = ShellExecuteExW(&launch);
        if (SUCCEEDED(apartment)) {
            CoUninitialize();
        }
        if (!started || !launch.hProcess) {
            return {};
        }
        overlay->process_.reset(launch.hProcess);
        const HANDLE waiting[]{overlay->process_.get(), overlay->lost_.get(), overlay->ready_.get()};
        if (!hasOverlayToken(overlay->process_.get())
            || WaitForMultipleObjects(3, waiting, FALSE, 3000) != WAIT_OBJECT_0 + 2
            || !overlay->active()) {
            return {};
        }
        startup.reset();
        overlay->publisher_.start(profile, prefix, std::move(image));
        return overlay;
    }

    bool active() const
    {
        return process_ && WaitForSingleObject(process_.get(), 0) == WAIT_TIMEOUT
            && WaitForSingleObject(lost_.get(), 0) == WAIT_TIMEOUT;
    }

    bool refreshArtwork() const
    {
        return active() && publisher_.request();
    }

    bool hotkeyUnavailable() const
    {
        return hotkeyUnavailable_ && WaitForSingleObject(hotkeyUnavailable_.get(), 0) == WAIT_OBJECT_0;
    }

private:
    static Handle makeEvent(const std::wstring &name)
    {
        SetLastError(ERROR_SUCCESS);
        Handle event(CreateEventW(nullptr, TRUE, FALSE, name.c_str()));
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            return {};
        }
        return event;
    }

    static bool hasOverlayToken(HANDLE process)
    {
        HANDLE rawToken = nullptr;
        if (!OpenProcessToken(process, TOKEN_QUERY, &rawToken)) {
            return false;
        }
        const Handle token(rawToken);
        DWORD uiAccess = 0;
        DWORD size = 0;
        TOKEN_ELEVATION elevation{};
        return GetTokenInformation(token.get(), TokenUIAccess, &uiAccess, sizeof uiAccess, &size)
            && uiAccess != 0
            && GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof elevation, &size)
            && !elevation.TokenIsElevated;
    }

    PrivacyArtworkPublisher publisher_;
    Handle ready_;
    Handle stop_;
    Handle lost_;
    Handle hotkeyUnavailable_;
    Handle process_;
};

}  // namespace aurora::host
#endif
