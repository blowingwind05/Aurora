// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "HostCompanionServer.h"
#include <memory>

namespace Aurora::Host {

class WindowsClipboardPipeClient final {
public:
    WindowsClipboardPipeClient();
    // Only local fixture names starting with AuroraClipboardTest- can opt out of the SYSTEM check.
    WindowsClipboardPipeClient(QString pipeName, CompanionPlatform platform, bool allowTestServer);
    ~WindowsClipboardPipeClient();

    void start();
    void stop();

private:
    struct Reader;
    QString pipeName_;
    CompanionPlatform platform_;
    bool allowTestServer_;
    std::unique_ptr<Reader> reader_;
};

} // namespace Aurora::Host
