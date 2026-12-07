// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "BundledHost.h"

#include <memory>

namespace Aurora::Host {

// Supervises the standalone AuroraAgent sidecar (`AURORA/AGENT/1` TCP 43827) alongside BundledHost.
class BundledAgent
{
public:
    static constexpr quint16 defaultPort = 43827;

    explicit BundledAgent(HostLayout layout);
    ~BundledAgent();

    bool start(QString &error);
    void beginStop();
    void stop();
    bool running() const;

private:
    struct Impl;
    HostLayout layout_;
    std::unique_ptr<Impl> impl_;
};

} // namespace Aurora::Host
