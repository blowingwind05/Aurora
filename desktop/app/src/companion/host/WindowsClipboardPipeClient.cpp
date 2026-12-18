// SPDX-License-Identifier: GPL-3.0-only
#include "WindowsClipboardPipeClient.h"

#include <utility>

#ifdef Q_OS_WIN
#include <QCoreApplication>
#include <QJsonDocument>
#include <windows.h>
#include <aclapi.h>
#include <algorithm>
#include <thread>
#endif

namespace Aurora::Host {

namespace {
const auto productionPipe = QStringLiteral("AuroraHostCompanion.Clipboard.v1");

#ifdef Q_OS_WIN
constexpr int frameLimit = 512 * 1024;

struct CloseHandleDeleter {
    void operator()(HANDLE handle) const { CloseHandle(handle); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

bool systemServer(HANDLE pipe)
{
    PSID owner = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetSecurityInfo(pipe, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION,
                        &owner, nullptr, nullptr, nullptr, &descriptor) != ERROR_SUCCESS)
        return false;
    const bool ok = owner && IsWellKnownSid(owner, WinLocalSystemSid);
    LocalFree(descriptor);
    return ok;
}

// Cancel and drain an outstanding kernel operation before its buffer or OVERLAPPED leaves scope.
bool transfer(HANDLE pipe, bool write, char *buffer, DWORD size, DWORD &count, HANDLE done, HANDLE stop)
{
    OVERLAPPED operation{};
    operation.hEvent = done;
    ResetEvent(done);
    if (write ? WriteFile(pipe, buffer, size, &count, &operation)
              : ReadFile(pipe, buffer, size, &count, &operation))
        return count != 0;
    if (GetLastError() != ERROR_IO_PENDING)
        return false;
    const HANDLE events[] = {stop, done};
    if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
        CancelIoEx(pipe, &operation);
        GetOverlappedResult(pipe, &operation, &count, TRUE);
        return false;
    }
    return GetOverlappedResult(pipe, &operation, &count, FALSE) && count != 0;
}
#endif
} // namespace

struct WindowsClipboardPipeClient::Reader {
#ifdef Q_OS_WIN
    // Queued GUI work can outlive the reader. Each run has its own cancellation event.
    using Event = std::shared_ptr<void>;
    Event stopEvent{CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandleDeleter{}};
    Handle ioDone{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::thread thread;

    QString accessClipboard(bool writing, QString &text, const CompanionPlatform &platform)
    {
        struct Result {
            Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
            QString text;
            QString error;
        };
        auto result = std::make_shared<Result>();
        result->text = text;
        auto *app = QCoreApplication::instance();
        const auto invoke = [stop = stopEvent, result, writing, platform] {
            if (WaitForSingleObject(stop.get(), 0) == WAIT_TIMEOUT) {
                result->error = writing ? platform.writeClipboard(result->text) : platform.readClipboard(result->text);
            }
            SetEvent(result->done.get());
        };
        if (!app || !result->done || !QMetaObject::invokeMethod(app, invoke, Qt::QueuedConnection))
            return QStringLiteral("clipboard unavailable");
        const HANDLE events[] = {stopEvent.get(), result->done.get()};
        if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
            return QStringLiteral("clipboard stopped");
        text = std::move(result->text);
        return std::move(result->error);
    }

    QByteArray dispatch(const QByteArray &line, const CompanionPlatform &platform)
    {
        const auto request = QJsonDocument::fromJson(line).object();
        const auto id = request.value("id");
        const auto method = request.value("method").toString();
        QJsonObject reply{{"id", id.isDouble() ? id : QJsonValue(QJsonValue::Null)}};
        const bool writing = method == QLatin1String("clipboard.set");
        auto text = request.value("text").toString();
        QString error;
        if (!id.isDouble() || (writing && (!request.value("text").isString() || !platform.writeClipboard)) ||
            (!writing && (method != QLatin1String("clipboard.get") || !platform.readClipboard))) {
            error = QStringLiteral("invalid clipboard request");
        } else if (writing && (text.contains(QChar::Null) || text.toUtf8().size() > CompanionChunkLimit)) {
            error = QStringLiteral("invalid or oversized clipboard text");
        } else {
            error = accessClipboard(writing, text, platform);
            if (!writing && error.isEmpty()) {
                if (text.contains(QChar::Null) || text.toUtf8().size() > CompanionChunkLimit)
                    error = QStringLiteral("invalid or oversized clipboard text");
                else
                    reply.insert("text", text);
            }
        }
        reply.insert("ok", error.isEmpty());
        if (!error.isEmpty())
            reply.insert("error", error);
        auto frame = QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
        if (frame.size() > frameLimit)
            frame = QJsonDocument(QJsonObject{{"id", id}, {"ok", false}, {"error", "reply too large"}})
                .toJson(QJsonDocument::Compact) + '\n';
        return frame;
    }

    void serve(HANDLE pipe, const CompanionPlatform &platform)
    {
        QByteArray pending;
        char buffer[8192];
        while (WaitForSingleObject(stopEvent.get(), 0) == WAIT_TIMEOUT) {
            DWORD count = 0;
            if (!transfer(pipe, false, buffer, sizeof(buffer), count, ioDone.get(), stopEvent.get()))
                return;
            pending.append(buffer, int(count));
            int end = 0;
            while ((end = pending.indexOf('\n')) >= 0) {
                if (end >= frameLimit)
                    return;
                auto reply = dispatch(pending.left(end), platform);
                if (WaitForSingleObject(stopEvent.get(), 0) != WAIT_TIMEOUT)
                    return;
                pending.remove(0, end + 1);
                for (int offset = 0; offset < reply.size(); offset += int(count)) {
                    if (!transfer(pipe, true, reply.data() + offset, DWORD(reply.size() - offset),
                                  count, ioDone.get(), stopEvent.get()))
                        return;
                }
            }
            if (pending.size() >= frameLimit)
                return;
        }
    }

    void run(const QString &name, const CompanionPlatform &platform, bool allowTestServer)
    {
        if (name.isEmpty() || name.contains('/') || name.contains('\\') || name.contains(QChar::Null))
            return;
        const auto path = (QStringLiteral("\\\\.\\pipe\\") + name).toStdWString();
        DWORD delay = 1000;
        while (WaitForSingleObject(stopEvent.get(), 0) == WAIT_TIMEOUT) {
            const auto raw = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (raw != INVALID_HANDLE_VALUE) {
                Handle pipe(raw);
                if ((allowTestServer && name.startsWith(QLatin1String("AuroraClipboardTest-"))) || systemServer(raw)) {
                    delay = 1000;
                    serve(raw, platform);
                }
            }
            if (WaitForSingleObject(stopEvent.get(), delay) != WAIT_TIMEOUT)
                break;
            delay = std::min<DWORD>(delay * 2, 5000);
        }
    }
#endif
};

WindowsClipboardPipeClient::WindowsClipboardPipeClient()
    : WindowsClipboardPipeClient(productionPipe, nativeCompanionPlatform(), false)
{
}

WindowsClipboardPipeClient::WindowsClipboardPipeClient(QString name, CompanionPlatform platform, bool allowTestServer)
    : pipeName_(std::move(name)), platform_(std::move(platform)), allowTestServer_(allowTestServer)
{
}

WindowsClipboardPipeClient::~WindowsClipboardPipeClient()
{
    stop();
}

void WindowsClipboardPipeClient::start()
{
#ifdef Q_OS_WIN
    if (reader_)
        return;
    auto reader = std::make_unique<Reader>();
    if (!reader->stopEvent || !reader->ioDone)
        return;
    reader->thread = std::thread([this, ptr = reader.get()] { ptr->run(pipeName_, platform_, allowTestServer_); });
    reader_ = std::move(reader);
#endif
}

void WindowsClipboardPipeClient::stop()
{
#ifdef Q_OS_WIN
    if (reader_) {
        SetEvent(reader_->stopEvent.get());
        reader_->thread.join();
        reader_.reset();
    }
#endif
}

} // namespace Aurora::Host
