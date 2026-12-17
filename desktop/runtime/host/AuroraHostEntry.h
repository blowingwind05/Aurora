// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>
#include <string_view>

class AuroraHostBootstrap {
public:
    AuroraHostBootstrap() = default;
    ~AuroraHostBootstrap();
    AuroraHostBootstrap(const AuroraHostBootstrap&) = delete;
    AuroraHostBootstrap& operator=(const AuroraHostBootstrap&) = delete;

    bool initialize(bool serviceWorker = false);
    bool waitForStop() const;
    const std::string& password() const { return password_; }
    void clearPassword();

private:
    std::string password_;
#ifdef _WIN32
    bool initializeService();
    void* stopEvent_ = nullptr;
    void* readyEvent_ = nullptr;
#endif
};

// The Sunshine adapter keeps the existing profile and service initialization.
bool auroraHostProfileReady();
bool auroraHostServiceMode();
enum class AuroraHostServiceDesktop { Denied, Ordinary, Locked };
// Read the desktop admitted by the service policy for its current console.
AuroraHostServiceDesktop auroraHostServiceDesktop();
bool auroraHostConsoleLocked();
struct AuroraHostLockFocus {
    bool supported = false;
    bool passwordFocused = false;
};
AuroraHostLockFocus auroraHostServiceLockFocus();
// Compatibility for engine versions that still consume boolean admission.
bool auroraHostServiceDesktopAllowed();
using AuroraHostAuthorize = bool (*)(std::string_view);
void auroraHostServiceReady(AuroraHostAuthorize authorize);
#ifdef _WIN32
std::wstring auroraHostServiceOwnerSid();
int auroraRunServiceWgcWorker(const char* channelId);
std::string sanitizeServiceSunshineConfig(std::string_view input);
bool auroraHostSaveServiceConfig(std::string_view input);
#endif
void auroraHostCompanionExpireGrants();
int runAuroraHost(AuroraHostBootstrap& bootstrap, int argc, char** argv);
