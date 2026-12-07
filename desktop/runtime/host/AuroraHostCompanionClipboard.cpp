// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#include "AuroraHostCompanionRpc.h"
#include <algorithm>
#include <array>

namespace Aurora::Companion {
namespace {
constexpr size_t PipeLimit = 512 * 1024;
const RpcError unavailable{-32000, "desktop clipboard bridge unavailable"};
const RpcError locked{-32000, "clipboard unavailable while screen is locked"};

bool validText(const Json& text)
{
    if (!text.is_string()) return false;
    const auto& value = text.get_ref<const std::string&>();
    return value.size() <= ChunkLimit && value.find('\0') == value.npos;
}

// Always drain cancellation before releasing the OVERLAPPED or its buffer.
bool finishIo(HANDLE pipe, OVERLAPPED& io, HANDLE stop, DWORD timeout, DWORD& bytes)
{
    HANDLE events[] = {stop, io.hEvent};
    if (WaitForMultipleObjects(2, events, FALSE, timeout) == WAIT_OBJECT_0 + 1)
        return GetOverlappedResult(pipe, &io, &bytes, FALSE);
    CancelIoEx(pipe, &io);
    GetOverlappedResult(pipe, &io, &bytes, TRUE);
    return false;
}

DWORD transfer(HANDLE pipe, HANDLE stop, bool write, void* buffer, size_t size, Clock::time_point end)
{
    const auto timeout = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
    if (timeout <= 0) throw unavailable;
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) throw unavailable;
    OVERLAPPED io{};
    io.hEvent = event.get();
    DWORD bytes = 0;
    const BOOL done = write ? WriteFile(pipe, buffer, static_cast<DWORD>(size), &bytes, &io)
                            : ReadFile(pipe, buffer, static_cast<DWORD>(size), &bytes, &io);
    if (!done && (GetLastError() != ERROR_IO_PENDING ||
        !finishIo(pipe, io, stop, static_cast<DWORD>(timeout), bytes))) throw unavailable;
    if (!bytes) throw unavailable;
    return bytes;
}
}

bool ClipboardBridge::start()
{
    std::wstring owner = L"SY";
#ifdef AURORA_COMPANION_TEST
    if (options_.userOwnedTestPipe) owner = options_.ownerSid;
#endif
    const auto sddl = L"O:" + owner + L"D:P(A;;GA;;;SY)(A;;GRGW;;;" + options_.ownerSid + L")";
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
        return false;
    SECURITY_ATTRIBUTES security{sizeof(security), sd, FALSE};
    const HANDLE raw = CreateNamedPipeW(options_.pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &security);
    LocalFree(sd);
    if (raw == INVALID_HANDLE_VALUE) return false;
    pipe_.reset(raw);
    stop_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    reconnect_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!stop_ || !reconnect_) return false;
    listener_ = std::thread(&ClipboardBridge::listen, this);
    return true;
}

ClipboardBridge::~ClipboardBridge()
{
    if (listener_.joinable()) {
        SetEvent(stop_.get());
        listener_.join();
    }
}

bool ClipboardBridge::clientAllowed()
{
    ULONG pid = 0;
    DWORD session = MAXDWORD;
    if (!GetNamedPipeClientProcessId(pipe_.get(), &pid) || !ProcessIdToSessionId(pid, &session) ||
        session != options_.serviceSession || session != WTSGetActiveConsoleSessionId() ||
        !ImpersonateNamedPipeClient(pipe_.get())) return false;
    HANDLE token = nullptr;
    bool match = false;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) {
        Handle handle(token);
        match = tokenMatches(token, options_.ownerSid);
    }
    revertImpersonation();
    return match;
}

void ClipboardBridge::listen()
{
    Handle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    while (event && WaitForSingleObject(stop_.get(), 0) == WAIT_TIMEOUT) {
        ResetEvent(event.get());
        OVERLAPPED io{};
        io.hEvent = event.get();
        BOOL ready = ConnectNamedPipe(pipe_.get(), &io);
        if (!ready) {
            const auto error = GetLastError();
            DWORD ignored = 0;
            ready = error == ERROR_PIPE_CONNECTED || (error == ERROR_IO_PENDING &&
                finishIo(pipe_.get(), io, stop_.get(), INFINITE, ignored));
        }
        if (ready && clientAllowed()) {
            {
                std::lock_guard lock(mutex_);
                connected_ = true;
            }
            HANDLE events[] = {stop_.get(), reconnect_.get()};
            while (WaitForMultipleObjects(2, events, FALSE, 100) == WAIT_TIMEOUT) {
                std::lock_guard lock(mutex_);
                if (!connected_ || options_.desktopState() != AuroraHostServiceDesktop::Ordinary ||
                    !PeekNamedPipe(pipe_.get(), nullptr, 0, nullptr, nullptr, nullptr)) break;
            }
        }
        std::lock_guard lock(mutex_);
        connected_ = false;
        DisconnectNamedPipe(pipe_.get());
        ResetEvent(reconnect_.get());
    }
}

Json ClipboardBridge::request(const std::string& method, const Json& params)
{
    const auto deadline = Clock::now() + std::chrono::seconds(3);
    std::unique_lock<std::timed_mutex> lock(mutex_, std::defer_lock);
    if (!lock.try_lock_until(deadline)) throw unavailable;
    const auto disconnect = [&] {
        connected_ = false;
        SetEvent(reconnect_.get());
    };
    if (options_.desktopState() != AuroraHostServiceDesktop::Ordinary) {
        if (connected_) disconnect();
        throw locked;
    }
    if (!connected_) throw unavailable;
    Json request{{"id", ++nextId_}, {"method", method}};
    if (method == "clipboard.set") {
        if (!params.contains("text") || !validText(params["text"])) throw RpcError{-32602, "invalid clipboard text"};
        request["text"] = params["text"];
    }
    auto wire = request.dump() + '\n';
    if (wire.size() > PipeLimit) throw RpcError{-32602, "clipboard frame too large"};
    Json result;
    try {
        for (size_t at = 0; at < wire.size();)
            at += transfer(pipe_.get(), stop_.get(), true, wire.data() + at, wire.size() - at, deadline);
        std::string reply;
        std::array<char, 8192> buffer;
        do {
            const auto bytes = transfer(pipe_.get(), stop_.get(), false, buffer.data(), buffer.size(), deadline);
            reply.append(buffer.data(), bytes);
            if (reply.size() > PipeLimit) throw unavailable;
        } while (reply.find('\n') == reply.npos);
        if (reply.find('\n') != reply.size() - 1) throw unavailable;
        result = parseFrame(reply);
        if (result.at("id") != nextId_ || !result.at("ok").is_boolean()) throw unavailable;
        if (options_.desktopState() != AuroraHostServiceDesktop::Ordinary) throw locked;
        if (result.at("ok") == false) {
            if (!validText(result.at("error"))) throw unavailable;
        } else if (method == "clipboard.get" && !validText(result.at("text"))) throw unavailable;
    } catch (const RpcError&) {
        disconnect();
        throw;
    } catch (...) {
        disconnect();
        throw unavailable;
    }
    if (result.at("ok") == false) throw RpcError{-32000, result.at("error").get<std::string>()};
    if (method == "clipboard.set") return {{"ok", true}};
    return {{"text", result.at("text")}};
}
}
#endif
