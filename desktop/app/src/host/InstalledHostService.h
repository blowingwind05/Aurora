// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

namespace Aurora::Host {

class InstalledHostService
{
public:
    enum class Phase { Absent, Unavailable, Stopped, Starting, Running, Stopping, Paused };
    enum class Companion { Unknown, Missing, Starting, Ready };
    enum class Payload { Unknown, Current, Different };
    struct Status {
        Phase phase = Phase::Absent;
        quint32 processId = 0;
        bool ready = false;
        QString error;
        Companion companion = Companion::Unknown;
        Payload payload = Payload::Unknown;
    };

    virtual ~InstalledHostService() = default;
    virtual Status status() = 0;
    virtual bool start(QString &error) = 0;
    virtual bool stop(QString &error) = 0;
    virtual QString controlDirectory() const = 0;
};

#ifdef Q_OS_WIN
std::unique_ptr<InstalledHostService> makeWindowsHostService();
#endif

} // namespace Aurora::Host
