// SPDX-License-Identifier: GPL-3.0-only
#include "WindowsClipboardPipeClient.h"
#include "aurora_clipboard.h"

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
constexpr int frameLimit = ClipboardFrameLimit;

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

    using Sessions = QHash<QString, std::shared_ptr<ClipboardSession>>;

    QString syncClipboard(Sessions &sessions, const QJsonObject &request, QJsonObject &reply, const std::shared_ptr<QByteArray> &body,
                          const CompanionPlatform &platform, const std::shared_ptr<void> &pipe)
    {
        const auto scope = request.value("scope").toString();
        if (scope.isEmpty() || scope.size() > 20 || !scope.toULongLong())
            return QStringLiteral("invalid clipboard scope");
        if (request.value("method") == QStringLiteral("clipboard.close")) {
            sessions.remove(scope);
            return {};
        }
        if (!request.value("params").isObject() || !platform.readClipboard || !platform.writeClipboard ||
            !platform.lockState || (!sessions.contains(scope) && sessions.size() >= 32))
            return QStringLiteral("invalid clipboard request");

        struct Result {
            Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
            QJsonObject value;
        };
        const auto result = std::make_shared<Result>();
        auto &session = sessions[scope];
        if (!session) session = std::make_shared<ClipboardSession>();
        // A blocked GUI can outlive the service's I/O deadline. Recheck this exact
        // pipe instance and console on the GUI thread before touching the clipboard.
        auto guarded = platform;
        guarded.lockState = [stop = stopEvent, pipe, query = platform.lockState](bool &locked, bool &supported) {
            DWORD current = MAXDWORD;
            if (WaitForSingleObject(stop.get(), 0) != WAIT_TIMEOUT ||
                !PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, nullptr, nullptr) ||
                !ProcessIdToSessionId(GetCurrentProcessId(), &current) || current != WTSGetActiveConsoleSessionId())
                return QStringLiteral("clipboard stopped");
            return query(locked, supported);
        };
        if (!result->done || !session->submit(guarded, request.value("params").toObject(), [result](QJsonObject value) {
                result->value = std::move(value);
                SetEvent(result->done.get());
            }, body)) return QStringLiteral("clipboard unavailable");
        const HANDLE events[] = {stopEvent.get(), result->done.get()};
        for (;;) {
            const auto status = WaitForMultipleObjects(2, events, FALSE, 100);
            if (status == WAIT_OBJECT_0 + 1) break;
            if (status != WAIT_TIMEOUT || !PeekNamedPipe(pipe.get(), nullptr, 0, nullptr, nullptr, nullptr))
                return QStringLiteral("clipboard stopped");
        }
        reply.insert("result", result->value);
        return {};
    }

    QByteArray dispatch(const QJsonObject &request, const CompanionPlatform &platform,
                        Sessions &sessions, const std::shared_ptr<void> &pipe,
                        const std::shared_ptr<QByteArray> &body)
    {
        const auto id = request.value("id");
        const auto method = request.value("method").toString();
        QJsonObject reply{{"id", id.isDouble() ? id : QJsonValue(QJsonValue::Null)}};
        const bool writing = method == QLatin1String("clipboard.set");
        auto text = request.value("text").toString();
        QString error;
        if (id.isDouble() && (method == QLatin1String("clipboard.sync") || method == QLatin1String("clipboard.close"))) {
            error = syncClipboard(sessions, request, reply, body, platform, pipe);
        } else if (!id.isDouble() || (writing && (!request.value("text").isString() || !platform.writeClipboard)) ||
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
        if (body) {
            const auto result = reply.value("result").toObject();
            if (!error.isEmpty() || !result.value("ok").toBool() || !result.contains("chunk"))
                body->clear();
            reply.insert("length", int(body->size()));
        }
        auto frame = QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n';
        if (frame.size() > frameLimit)
            frame = QJsonDocument(QJsonObject{{"id", id}, {"ok", false}, {"error", "reply too large"}})
                .toJson(QJsonDocument::Compact) + '\n';
        return frame;
    }

    void serve(const std::shared_ptr<void> &connection, const CompanionPlatform &platform)
    {
        const auto pipe = connection.get();
        Sessions sessions; // Disconnect, stop or malformed frame invalidates all scopes.
        QByteArray pending;
        char buffer[65536];
        while (WaitForSingleObject(stopEvent.get(), 0) == WAIT_TIMEOUT) {
            DWORD count = 0;
            if (!transfer(pipe, false, buffer, sizeof(buffer), count, ioDone.get(), stopEvent.get()))
                return;
            pending.append(buffer, int(count));
            int end = 0;
            while ((end = pending.indexOf('\n')) >= 0) {
                if (end >= frameLimit)
                    return;
                const auto request = QJsonDocument::fromJson(pending.left(end)).object();
                pending.remove(0, end + 1);
                // Only the local service can opt into a length-delimited binary body.
                std::shared_ptr<QByteArray> body;
                if (request.value("binary").toBool()) {
                    const int size = request.value("length").toInt(-1);
                    if (size < 0 || size > ACB_PNG_BYTES ||
                        (size && !request.value("params").toObject().contains("chunk"))) return;
                    body = std::make_shared<QByteArray>(pending.left(size));
                    pending.remove(0, body->size());
                    int at = int(body->size());
                    body->resize(size);
                    while (at < size) {
                        if (!transfer(pipe, false, body->data()+at, DWORD(size-at), count,
                                      ioDone.get(), stopEvent.get())) return;
                        at += int(count);
                    }
                }
                auto reply = dispatch(request, platform, sessions, connection, body);
                if (WaitForSingleObject(stopEvent.get(), 0) != WAIT_TIMEOUT)
                    return;
                for (int offset = 0; offset < reply.size(); offset += int(count)) {
                    if (!transfer(pipe, true, reply.data() + offset, DWORD(reply.size() - offset),
                                  count, ioDone.get(), stopEvent.get()))
                        return;
                }
                if (body && !body->isEmpty()) {
                    for (int at=0; at<body->size(); at+=int(count)) {
                        if (!transfer(pipe, true, body->data()+at, DWORD(body->size()-at),
                                      count, ioDone.get(), stopEvent.get())) return;
                    }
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
                std::shared_ptr<void> pipe(raw, CloseHandleDeleter{});
                if ((allowTestServer && name.startsWith(QLatin1String("AuroraClipboardTest-"))) || systemServer(raw)) {
                    delay = 1000;
                    serve(pipe, platform);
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
