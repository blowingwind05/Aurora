// SPDX-License-Identifier: GPL-3.0-only
#include "StreamProcess.h"
#include "../../../../runtime/stream/AuroraStreamSessionProtocol.h"

#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QThread>

#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace Aurora::Stream {

Q_LOGGING_CATEGORY(streamDiagnostics, "aurora.stream.diagnostics")

#ifdef Q_OS_WIN
struct StreamProcess::WindowsJob
{
    ~WindowsJob()
    {
        if (attributes)
            DeleteProcThreadAttributeList(attributes);
        if (handle)
            CloseHandle(handle);
    }

    bool initialize()
    {
        handle = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!handle || !SetInformationJobObject(handle, JobObjectExtendedLimitInformation, &limits, sizeof limits))
            return false;

        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size)
            return false;
        storage = std::make_unique<unsigned char[]>(size);
        auto *list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.get());
        if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
            return false;
        attributes = list;
        return UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                         &handle, sizeof handle, nullptr, nullptr) != FALSE;
    }

    void configure(QProcess::CreateProcessArguments &arguments)
    {
        // Create the process in the job, so the executable cannot run unbound.
        startup.StartupInfo = *arguments.startupInfo;
        startup.StartupInfo.cb = sizeof startup;
        startup.lpAttributeList = attributes;
        arguments.startupInfo = &startup.StartupInfo;
        arguments.flags |= CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
    }

    HANDLE handle = nullptr;
    std::unique_ptr<unsigned char[]> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = nullptr;
    STARTUPINFOEXW startup{};
};
#endif

StreamProcess::StreamProcess(QObject *parent) : QProcess(parent)
{
    setInputChannelMode(ForwardedInputChannel);
    connect(this, &QProcess::readyReadStandardError, this, &StreamProcess::drainStandardError);
#ifdef Q_OS_WIN
    connect(this, qOverload<int, ExitStatus>(&QProcess::finished), this, [this] { job_.reset(); });
    connect(this, &QProcess::errorOccurred, this, [this](ProcessError error) {
        if (error == FailedToStart)
            job_.reset();
    });
#endif
}

StreamProcess::~StreamProcess()
{
    blockSignals(true);
    cancel();
    if (state() != NotRunning)
        waitForFinished(2000);
}

bool StreamProcess::launch(const Command &command, QString *error)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (error)
        error->clear();
    if (launchRequested_ || state() != NotRunning) {
        if (error)
            *error = QStringLiteral("The Moonlight process already has a launch request.");
        return false;
    }
    const QFileInfo program(command.program);
    if (!program.isAbsolute() || program.fileName().isEmpty() || command.workingDirectory != program.absolutePath()
        || command.arguments.isEmpty()) {
        if (error)
            *error = QStringLiteral("Invalid Moonlight launch command.");
        return false;
    }

#ifdef Q_OS_WIN
    job_ = std::make_unique<WindowsJob>();
    if (!job_->initialize()) {
        job_.reset();
        if (error)
            *error = QStringLiteral("Could not bind the Moonlight process to Aurora.");
        return false;
    }
    setCreateProcessArgumentsModifier([this](CreateProcessArguments *arguments) {
        job_->configure(*arguments);
    });
#endif

    launchRequested_ = true;
    setProgram(command.program);
    setWorkingDirectory(command.workingDirectory);
    setArguments(command.arguments);
    auto environment = command.environment;
    environment.remove(StreamSession::StderrCapture);
    if (command.captureOutput)
        environment.insert(StreamSession::StderrCapture, QStringLiteral("1"));
    setProcessEnvironment(environment);
    setProcessChannelMode(command.captureOutput ? SeparateChannels : ForwardedChannels);
    QProcess::start();
    return true;
}

void StreamProcess::cancel()
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (state() != NotRunning)
        kill();
}

void StreamProcess::drainStandardError()
{
    const auto bytes = readAllStandardError();
    int start = 0;
    while (start < bytes.size()) {
        const int newline = bytes.indexOf('\n', start);
        const int end = newline < 0 ? static_cast<int>(bytes.size()) : newline + 1;
        if (!stderrLongLine_) {
            const int room = DiagnosticTailLimit - static_cast<int>(stderrLine_.size());
            stderrLine_.append(bytes.constData() + start, qMin(end - start, room));
            if (end - start > room) {
                // A truncated line can contain a partial credential name or value.
                redactDiagnosticLine(stderrLine_, stderrPrivateKey_);
                stderrLongLine_ = true;
                stderrLine_.clear();
            }
        }
        if (newline >= 0) {
            appendDiagnostic(stderrLongLine_ ? QByteArray("[oversized stderr line omitted]\n")
                                             : redactDiagnosticLine(stderrLine_, stderrPrivateKey_));
            stderrLine_.clear();
            stderrLongLine_ = false;
        }
        start = end;
    }
}

QByteArray StreamProcess::redactDiagnosticLine(const QByteArray &line, bool &privateKey) const
{
    if (line.isEmpty())
        return {};
    auto text = QString::fromUtf8(line);
    static const QRegularExpression privateKeyBegin(QStringLiteral(R"(-----BEGIN [^-\r\n]*PRIVATE KEY-----)"));
    static const QRegularExpression privateKeyEnd(QStringLiteral(R"(-----END [^-\r\n]*PRIVATE KEY-----)"));
    if (privateKey || privateKeyBegin.match(text).hasMatch()) {
        privateKey = !privateKeyEnd.match(text).hasMatch();
        return "[private key redacted]\n";
    }

    static const QRegularExpression token(QStringLiteral("[0-9a-f]{32,}"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression query(QStringLiteral(R"((\?)[^\s<>"']*=\S*)"));
    static const QRegularExpression credentials(QStringLiteral(
        R"re((\b(?:password|passwd|passphrase|pwd|(?:client[_. -]?)?secret|(?:access[_. -]?|refresh[_. -]?|session[_. -]?)?token|api[_. -]?key|private[_. -]?key|certificate[_. -]?key|authorization|cookie|rikey(?:id)?)["']?[ \t]*[:=][ \t]*)[^\r\n]*)re"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression userInfo(QStringLiteral(R"((://)[^/\s@]+@)"));
    text.replace(userInfo, QStringLiteral("\\1[redacted]@"));
    text.replace(query, QStringLiteral("\\1[redacted]"));
    text.replace(credentials, QStringLiteral("\\1[redacted]"));
    text.replace(token, QStringLiteral("[redacted]"));
    return text.toUtf8();
}

void StreamProcess::appendDiagnostic(const QByteArray &line)
{
    if (line.size() >= DiagnosticTailLimit) {
        stderrTail_ = line.right(DiagnosticTailLimit);
        stderrOffset_ = 0;
        return;
    }
    const int fill = qMin(DiagnosticTailLimit - static_cast<int>(stderrTail_.size()), static_cast<int>(line.size()));
    stderrTail_.append(line.constData(), fill);
    const int remaining = static_cast<int>(line.size()) - fill;
    if (remaining == 0)
        return;
    const int first = qMin(DiagnosticTailLimit - stderrOffset_, remaining);
    std::memcpy(stderrTail_.data() + stderrOffset_, line.constData() + fill, first);
    std::memcpy(stderrTail_.data(), line.constData() + fill + first, remaining - first);
    stderrOffset_ = (stderrOffset_ + remaining) % DiagnosticTailLimit;
}

QByteArray StreamProcess::diagnosticTail()
{
    drainStandardError();
    auto tail = stderrTail_.mid(stderrOffset_) + stderrTail_.left(stderrOffset_);
    bool privateKey = stderrPrivateKey_;
    tail += stderrLongLine_ ? QByteArray("[oversized stderr line omitted]\n")
                            : redactDiagnosticLine(stderrLine_, privateKey);
    return tail.right(DiagnosticTailLimit);
}

void StreamProcess::logDiagnosticTail(const char *reason)
{
    const auto tail = diagnosticTail();
    if (!tail.isEmpty())
        qCWarning(streamDiagnostics) << reason << "Moonlight stderr" << QString::fromUtf8(tail);
}

} // namespace Aurora::Stream
