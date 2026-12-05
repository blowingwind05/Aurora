// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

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
// Compatibility for engine versions that still consume boolean admission.
bool auroraHostServiceDesktopAllowed();
void auroraHostServiceReady();
int runAuroraHost(AuroraHostBootstrap& bootstrap, int argc, char** argv);
