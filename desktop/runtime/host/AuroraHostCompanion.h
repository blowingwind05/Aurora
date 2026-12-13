// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "AuroraHostEntry.h"

#ifdef _WIN32
#include <filesystem>
#include <functional>
#include <memory>

namespace Aurora::Companion {
struct ClientAuthorizer {
    std::function<bool(std::string_view)> authorizeNewConnection;
    std::function<bool(std::string_view)> stillPaired;
};
struct Options {
    std::filesystem::path profile;
    std::wstring ownerSid;
    unsigned long serviceSession = 0;
    unsigned short port = 43827;
    std::wstring pipeName = LR"(\\.\pipe\AuroraHostCompanion.Clipboard.v1)";
    std::function<AuroraHostServiceDesktop()> desktopState = auroraHostServiceDesktop;
    std::function<bool()> consoleLocked = auroraHostConsoleLocked;
    std::function<AuroraHostLockFocus()> lockFocus = auroraHostServiceLockFocus;
    ClientAuthorizer clients;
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
