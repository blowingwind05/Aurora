// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "StreamCommand.h"

#include <QProcess>

#include <memory>

namespace Aurora::Stream {

// A single child on the caller's Qt event-loop thread. Use QProcess signals
// and readAllStandardOutput() to consume the child's original protocol.
class StreamProcess final : public QProcess
{
public:
    static constexpr int DiagnosticTailLimit = 64 * 1024;
    explicit StreamProcess(QObject *parent = nullptr);
    ~StreamProcess() override;

    // A true return means the launch was requested. Observe started(),
    // errorOccurred() and finished() for the asynchronous result.
    bool launch(const Command &command, QString *error = nullptr);
    void cancel();
    QByteArray diagnosticTail();
    void logDiagnosticTail(const char *reason);

private:
    using QProcess::start;
    using QProcess::startDetached;
    void drainStandardError();
    QByteArray redactDiagnosticLine(const QByteArray &line, bool &privateKey) const;
    void appendDiagnostic(const QByteArray &line);

#ifdef Q_OS_WIN
    struct WindowsJob;
    std::unique_ptr<WindowsJob> job_;
#endif
    bool launchRequested_ = false;
    QByteArray stderrLine_;
    QByteArray stderrTail_;
    int stderrOffset_ = 0;
    bool stderrLongLine_ = false;
    bool stderrPrivateKey_ = false;
};

} // namespace Aurora::Stream
