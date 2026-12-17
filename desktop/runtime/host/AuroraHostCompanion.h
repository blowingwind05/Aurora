// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AuroraHostEntry.h"

#ifdef _WIN32
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace Aurora::Companion {
struct ClientAuthorizer {
    std::function<bool(std::string_view)> authorizeNewConnection;
    std::function<bool(std::string_view)> stillPaired;
};
// Windows 11 can keep the Default desktop selected while the session is locked.
// Session status must not grant access to the user's desktop or clipboard.
struct ConsoleSnapshot {
    AuroraHostServiceDesktop desktop;
    std::optional<bool> locked;

    bool ordinaryUnlocked() const {
        return desktop == AuroraHostServiceDesktop::Ordinary && locked == false;
    }
    bool confirmedLockDesktop() const {
        return desktop == AuroraHostServiceDesktop::Locked && locked == true;
    }
    bool lockCurtain() const {
        return desktop == AuroraHostServiceDesktop::Ordinary && locked == true;
    }
};
struct Options {
    std::filesystem::path profile;
    std::wstring ownerSid;
    unsigned long serviceSession = 0;
    unsigned short port = 43827;
    std::wstring pipeName = LR"(\\.\pipe\AuroraHostCompanion.Clipboard.v1)";
    std::function<AuroraHostServiceDesktop()> desktopState = auroraHostServiceDesktop;
    std::function<std::optional<bool>(unsigned long)> consoleLockFlag;
    ConsoleSnapshot consoleSnapshot() const {
        const auto desktop = desktopState();
        if (desktop == AuroraHostServiceDesktop::Denied || !consoleLockFlag)
            return {desktop, std::nullopt};
        return {desktop, consoleLockFlag(serviceSession)};
    }
    std::function<AuroraHostLockFocus()> lockFocus = auroraHostServiceLockFocus;
    ClientAuthorizer clients;
    // Local diagnostic snapshot only. Never part of the network protocol.
    std::function<bool(std::string_view)> publishDiagnostics;
#ifdef AURORA_COMPANION_TEST
    // Standalone fixture runs under an ordinary user token.
    std::filesystem::path testShare;
    bool userOwnedTestPipe = false;
#endif
};
class Server {
public:
    explicit Server(Options options);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;
    bool start();
    void notifyGrantsExpired();
    unsigned short port() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
bool pairedInState(const std::filesystem::path& file, std::string_view pem);
bool startService(Options options);
void stopService();
}
#endif
