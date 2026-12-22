// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#include "AuroraHostCompanionRpc.h"
#include <algorithm>
#include <array>
#include "aurora_ws.h"
#include <utility>
#include <objbase.h>
#include <openssl/evp.h>

namespace Aurora::Companion {
namespace {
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
                ++generation_;
                connected_ = true;
            }
            HANDLE events[] = {stop_.get(), reconnect_.get()};
            while (WaitForMultipleObjects(2, events, FALSE, 100) == WAIT_TIMEOUT) {
                std::lock_guard lock(mutex_);
                if (!connected_ || !options_.consoleSnapshot().ordinaryUnlocked() ||
                    !PeekNamedPipe(pipe_.get(), nullptr, 0, nullptr, nullptr, nullptr)) break;
            }
        }
        std::lock_guard lock(mutex_);
        connected_ = false;
        DisconnectNamedPipe(pipe_.get());
        ResetEvent(reconnect_.get());
    }
}

ClipboardBridge::Session::~Session()
{
    if (!scope) return;
    try {
        bridge.request(*this, "clipboard.close", Json::object());
    } catch (...) {
        // Failed close I/O drops the pipe and all its desktop endpoints.
    }
}

Json ClipboardBridge::request(Session& session, const std::string& method, const Json& params,
                              std::string_view body, std::string* received, size_t limit)
{
    const bool closing = method == "clipboard.close";
    const auto deadline = Clock::now() + std::chrono::seconds(
        std::max(body.size(), limit) > ClipboardFileBlock ? 30 : 3);
    std::unique_lock<std::timed_mutex> lock(mutex_, std::defer_lock);
    // Do not abandon a live desktop scope on contention during teardown.
    if (closing) lock.lock();
    else if (session.binary && params.empty() && !received) {
        // Idle polls must not stall a control connection behind another scope's image.
        if (!lock.try_lock()) return {{"ok",true}};
    } else if (!lock.try_lock_until(deadline)) throw unavailable;
    if (!closing && session.revoked) throw unavailable;
    const auto disconnect = [&] {
        connected_ = false;
        SetEvent(reconnect_.get());
    };
    if (options_.serviceSession != WTSGetActiveConsoleSessionId()) {
        if (connected_) disconnect();
        throw unavailable;
    }
    if (!options_.consoleSnapshot().ordinaryUnlocked()) {
        if (connected_) disconnect();
        throw locked;
    }
    if (!connected_) throw unavailable;
    if (session.generation && session.generation != generation_) throw unavailable;
    session.generation = generation_;
    Json request{{"id", ++nextId_}, {"method", method}};
    if (method == "clipboard.sync" || closing) {
        // Peer parameters are opaque. Only this service assigns pipe scopes.
        if (!session.scope) session.scope = nextId_;
        request["scope"] = std::to_string(session.scope);
        if (!closing) request["params"] = params;
    } else if (method == "clipboard.set") {
        if (!params.contains("text") || !validText(params["text"])) throw RpcError{-32602, "invalid clipboard text"};
        request["text"] = params["text"];
    }
    if (session.binary) {
        request["binary"] = true;
        request["length"] = body.size();
    }
    auto wire = request.dump() + '\n';
    if (wire.size() > ClipboardFrameLimit) throw RpcError{-32602, "clipboard frame too large"};
    Json result;
    try {
        for (size_t at = 0; at < wire.size();)
            at += transfer(pipe_.get(), stop_.get(), true, wire.data() + at, wire.size() - at, deadline);
        for (size_t at = 0; at < body.size();) {
            if (session.revoked) throw unavailable;
            at += transfer(pipe_.get(), stop_.get(), true, const_cast<char*>(body.data()) + at,
                           std::min<size_t>(65536, body.size() - at), deadline);
        }
        std::string reply;
        std::array<char, 65536> buffer;
        do {
            const auto bytes = transfer(pipe_.get(), stop_.get(), false, buffer.data(), buffer.size(), deadline);
            reply.append(buffer.data(), bytes);
            if (reply.size() > ClipboardFrameLimit) throw unavailable;
        } while (reply.find('\n') == reply.npos);
        // A byte-mode pipe can coalesce the header and the first raw block.
        const size_t start = reply.find('\n') + 1;
        result = parseFrame(std::string_view(reply).substr(0, start-1));
        if (session.binary) {
            if (!result.at("length").is_number_unsigned() || result.at("length").get<uint64_t>() > limit)
                throw unavailable;
            const size_t size = result.at("length").get<size_t>();
            const auto buffered = reply.size()-start;
            if (buffered > size || (size && !received)) throw unavailable;
            if (received) {
                received->assign(reply.data()+start,buffered);
                received->resize(size);
                for (size_t at = buffered; at < size;) {
                    at += transfer(pipe_.get(), stop_.get(), false, received->data()+at,
                                   std::min<size_t>(65536,size-at), deadline);
                }
            }
        } else if (reply.size() != start) throw unavailable;
        if (result.at("id") != nextId_ || !result.at("ok").is_boolean()) throw unavailable;
        if (options_.serviceSession != WTSGetActiveConsoleSessionId()) throw unavailable;
        if (!options_.consoleSnapshot().ordinaryUnlocked()) throw locked;
        if (closing && result.at("ok") == false) throw unavailable;
        if (method == "clipboard.sync" && result.at("ok") == true) {
            if (!result.at("result").is_object()) throw unavailable;
            return result.at("result");
        }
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
    if (closing || method == "clipboard.set") return {{"ok", true}};
    return {{"text", result.at("text")}};
}

namespace {
const RpcError invalidClipboard{-32602, "invalid clipboard message"};

std::string sessionId()
{
    GUID guid;
    if (CoCreateGuid(&guid) != S_OK) throw unavailable;
    wchar_t text[39];
    if (StringFromGUID2(guid, text, 39) != 39) throw unavailable;
    return std::string(text + 1, text + 37);
}

bool uuid(const Json& value)
{
    return value.is_string() && aurora::ws::uuid(value.get_ref<const std::string&>()) &&
           value != "00000000-0000-0000-0000-000000000000";
}

std::string encodeText(const std::string& bytes)
{
    std::string text(4 * ((bytes.size() + 2) / 3) + 1, '\0');
    int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(text.data()),
                            reinterpret_cast<const unsigned char*>(bytes.data()), int(bytes.size()));
    if (n <= 0) throw invalidClipboard;
    text.resize(n);
    return text;
}

std::string decodeText(const std::string& text)
{
    if (text.empty() || text.size() % 4 || text.size() > 4 * ((ChunkLimit + 2) / 3))
        throw invalidClipboard;
    std::string bytes(text.size() / 4 * 3, '\0');
    int n = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(bytes.data()),
                            reinterpret_cast<const unsigned char*>(text.data()), int(text.size()));
    if (n <= 0) throw invalidClipboard;
    bytes.resize(n - (text.back() == '=') - (text[text.size()-2] == '='));
    if (bytes.size() > ChunkLimit || encodeText(bytes) != text) throw invalidClipboard;
    return bytes;
}

bool pngHeader(const std::string& bytes)
{
    if (bytes.size() < 24 || bytes.compare(0, 16, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)) return false;
    auto dimension = [&](int at) {
        uint32_t n = 0;
        for (int i = 0; i < 4; ++i) n = (n << 8) | static_cast<unsigned char>(bytes[at+i]);
        return n;
    };
    const auto w = dimension(16), h = dimension(20);
    return w && h && w <= 16384 && h <= 16384 && w*h <= 32*1024*1024;
}

// The desktop endpoint still validates paths and decodes the PNG before commit.
ClipboardSubscription::Ticket translateOffer(Json& offer, bool upload)
{
    if (!offer.is_object() || !uuid(offer.at("id")) || !offer.at("size").is_number_unsigned())
        throw invalidClipboard;
    auto ticket = std::make_shared<ClipboardSubscription::Transfer>();
    ticket->id = offer.at("id").get<std::string>();
    ticket->size = offer.at("size").get<uint64_t>();
    ticket->upload = upload;
    ticket->png = offer.at("kind") == "png";
    if (offer.at("kind") == "text") {
        if (!ticket->size || ticket->size > ChunkLimit || offer.size() != 4) throw invalidClipboard;
        if (!upload) {
            offer["text"] = decodeText(offer.at("inline").get_ref<const std::string&>());
            offer.erase("inline");
        }
        const auto& text = offer.at("text");
        if (!validText(text) || text.get_ref<const std::string&>().size() != ticket->size)
            throw invalidClipboard;
        if (upload) {
            offer["inline"] = encodeText(text.get_ref<const std::string&>());
            offer.erase("text");
        }
        return {};
    }
    if (ticket->png) {
        if (offer.size() != 3 || !ticket->size || ticket->size > ClipboardPngLimit) throw invalidClipboard;
    } else {
        if (offer.at("kind") != "files" || offer.size() != 4 || ticket->size > (16ULL << 30))
            throw invalidClipboard;
        const auto& entries = offer.at("entries");
        if (!entries.is_array() || entries.empty() || entries.size() > 1024) throw invalidClipboard;
        auto remaining = ticket->size;
        for (const auto& entry : entries) {
            if (entry.size() != 3 || !entry.at("path").is_string() || !entry.at("dir").is_boolean() ||
                !entry.at("size").is_number_unsigned() || entry.at("size").get<uint64_t>() > remaining)
                throw invalidClipboard;
            remaining -= entry.at("size").get<uint64_t>();
        }
        if (remaining) throw invalidClipboard;
    }
    return ticket;
}
}

ClipboardSubscription::ClipboardSubscription(ClipboardBridge& bridge, std::string pem)
    : peer(std::move(pem)), token(sessionId()), scope_{bridge, stopped, true}
{
    // Establish the desktop revision without publishing pre-subscription content.
    if (!exchange({{"stop", true}}).value("ok", false)) throw unavailable;
}

Json ClipboardSubscription::exchange(const Json& params, std::string_view body,
                                     std::string* received, size_t limit)
{
    try {
        return scope_.bridge.request(scope_, "clipboard.sync", params, body, received, limit);
    } catch (...) {
        stopped = true;
        throw;
    }
}

void ClipboardSubscription::clear()
{
    if (active_) active_->cancelled = true;
    active_.reset();
}

void ClipboardSubscription::changed(Json result)
{
    if (!result.value("ok", false)) {
        stopped = true;
        throw unavailable;
    }
    if (result.contains("chunk")) throw unavailable;
    if (result.value("cancel", false) || result.contains("offer")) clear();
    if (result.contains("offer")) active_ = translateOffer(result.at("offer"), false);
    if (active_ && result.contains("pull") && active_->upload && result.at("pull") == active_->id)
        active_->pulled = true;
    if (active_ && result.contains("reject") && result.at("reject") == active_->id) clear();
    if (result.size() > 1) notification_ = std::move(result);
}

Json ClipboardSubscription::sync(Json params)
{
    std::lock_guard lock(mutex_);
    for (auto it = params.begin(); it != params.end(); ++it) {
        const auto& key = it.key();
        if (key == "offer" || (key == "cancel" && it.value() == true)) continue;
        if ((key == "pull" || key == "reject" || key == "applied" || key == "offered") &&
            uuid(it.value())) continue;
        throw invalidClipboard;
    }
    if (params.contains("pull")) {
        // GET supplies the v2 pull only when the receiver actually starts reading.
        if (params.size() != 1 || !active_ || active_->upload || params.at("pull") != active_->id)
            throw invalidClipboard;
        return {{"ok",true}};
    }
    if (params.contains("offer") || params.contains("cancel")) {
        auto next = params.contains("offer") ? translateOffer(params.at("offer"), true) : Ticket{};
        clear();
        active_ = std::move(next);
        notification_ = nullptr;
    } else if (active_) {
        if (params.value("applied", "") == active_->id && (active_->upload ||
            (!active_->drained && active_->size))) throw invalidClipboard;
        if (params.value("reject", "") == active_->id || params.value("applied", "") == active_->id)
            clear();
        else if (active_->started && !active_->upload && !active_->drained) return {{"ok",true}};
    }
    changed(exchange(params));
    if (notification_.is_null()) return {{"ok",true}};
    return std::exchange(notification_, nullptr);
}

Json ClipboardSubscription::poll()
{
    std::unique_lock lock(mutex_, std::try_to_lock);
    if (!lock) return nullptr;
    // Empty v2 exchanges advance an active download, so only its worker may
    // consume them. A replacement offer seen by that worker is queued here.
    if (notification_.is_null() && !(active_ && active_->started && !active_->upload && !active_->drained))
        changed(exchange(Json::object()));
    return std::exchange(notification_, nullptr);
}

ClipboardSubscription::Ticket ClipboardSubscription::claim(const std::string& id, bool upload, uint64_t length)
{
    std::lock_guard lock(mutex_);
    if (stopped || !active_ || active_->started || active_->upload != upload || active_->id != id ||
        (upload && (!active_->pulled || length != active_->size))) return {};
    active_->started = true;
    return active_;
}

std::string ClipboardSubscription::download(const Ticket& ticket, uint64_t offset)
{
    std::lock_guard lock(mutex_);
    if (stopped || ticket != active_) throw unavailable;
    std::string bytes;
    const auto limit = ticket->png ? ticket->size : std::min<uint64_t>(ClipboardFileBlock,ticket->size-offset);
    auto result = exchange(offset ? Json::object() : Json{{"pull",ticket->id}}, {}, &bytes, size_t(limit));
    if (!result.contains("chunk")) {
        changed(std::move(result));
        throw unavailable;
    }
    const auto& chunk = result.at("chunk");
    if (!result.value("ok",false) || chunk.at("id") != ticket->id || chunk.at("offset") != offset)
        throw unavailable;
    if (bytes.empty() || chunk.contains("data") ||
        (ticket->png && (bytes.size() != ticket->size || !pngHeader(bytes)))) throw unavailable;
    if (offset + bytes.size() == ticket->size) ticket->drained = true;
    return bytes;
}

bool ClipboardSubscription::upload(const Ticket& ticket, uint64_t offset, const std::string& bytes)
{
    std::lock_guard lock(mutex_);
    if (stopped || ticket != active_ || (!offset && ticket->png && !pngHeader(bytes))) return false;
    auto result = exchange({{"chunk",{{"id",ticket->id},{"offset",offset}}}}, bytes);
    if (offset + bytes.size() == ticket->size && result.value("ok",false) &&
        result.value("applied","") == ticket->id) {
        active_.reset();
        return true;
    }
    changed(std::move(result));
    return ticket == active_ && offset + bytes.size() < ticket->size;
}

void ClipboardSubscription::abort(const Ticket& ticket)
{
    std::lock_guard lock(mutex_);
    if (stopped || ticket != active_) return;
    clear();
    changed(exchange({{"reject",ticket->id}}));
}
}
#endif
