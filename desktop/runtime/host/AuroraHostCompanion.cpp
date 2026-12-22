// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#include "AuroraHostCompanionRpc.h"
#include <ws2tcpip.h>
#include "aurora_ws.h"
#include <powrprof.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <deque>
#include <limits>

namespace Aurora::Companion {
namespace {
using namespace std::chrono_literals;
using Ssl = std::unique_ptr<SSL, decltype(&SSL_free)>;
using Context = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
constexpr auto RequestTimeout = 15s;
constexpr auto IdleTimeout = 60s;

bool waitSocket(SOCKET socket, bool writing, Clock::time_point deadline,
                const std::atomic<bool>* revoked = nullptr,
                const std::atomic<bool>* cancelled = nullptr, const std::atomic<bool>* stopped = nullptr)
{
    // On Windows shutdown(SD_BOTH) need not wake an idle select. Bound the
    // time a revoked session can retain a live clipboard offer.
    do {
        auto left = std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now()).count();
        if (left <= 0) return false;
        if (revoked && left > 100000) left = 100000;
        fd_set set;
        FD_ZERO(&set);
        FD_SET(socket, &set);
        timeval timeout{static_cast<long>(left / 1000000), static_cast<long>(left % 1000000)};
        const int ready = select(0, writing ? nullptr : &set, writing ? &set : nullptr, nullptr, &timeout);
        if (ready != 0) return ready == 1;
    } while (revoked && !*revoked && (!cancelled || !*cancelled) && (!stopped || !*stopped));
    return false;
}

template<class Operation>
int tlsIo(SSL* ssl, SOCKET socket, Clock::time_point deadline, Operation operation,
          const std::atomic<bool>* revoked = nullptr,
          const std::atomic<bool>* cancelled = nullptr, const std::atomic<bool>* stopped = nullptr)
{
    while ((!revoked || !*revoked) && (!cancelled || !*cancelled) && (!stopped || !*stopped) &&
           Clock::now() < deadline) {
        ERR_clear_error();
        const int result = operation();
        if (result > 0) return result;
        const auto error = SSL_get_error(ssl, result);
        if ((error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) ||
            !waitSocket(socket, error == SSL_ERROR_WANT_WRITE, deadline, revoked, cancelled, stopped)) break;
    }
    return 0;
}

int verifyPeer(int ok, X509_STORE_CTX* ctx)
{
    return ok || (X509_STORE_CTX_get_error_depth(ctx) == 0 &&
        X509_STORE_CTX_get_error(ctx) == X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT);
}

bool currentLeaf(const X509* cert)
{
    const auto now = std::time(nullptr);
    if (!cert || now == std::time_t(-1)) return false;
    const auto start = ASN1_TIME_cmp_time_t(X509_get0_notBefore(cert), now);
    return (start == -1 || start == 0) && ASN1_TIME_cmp_time_t(X509_get0_notAfter(cert), now) == 1;
}

std::string peerPem(SSL* ssl)
{
    auto cert = SSL_get0_peer_certificate(ssl);
    if (!currentLeaf(cert)) return {};
    std::unique_ptr<BIO, decltype(&BIO_free)> bio(BIO_new(BIO_s_mem()), BIO_free);
    if (!bio || !PEM_write_bio_X509(bio.get(), cert)) return {};
    char* data = nullptr;
    const long count = BIO_get_mem_data(bio.get(), &data);
    return count > 0 ? std::string(data, count) : std::string{};
}

// Adjust the thread token so concurrent RPCs never share a temporary privilege.
bool power(const std::string& action)
{
    if (action == "lock") return LockWorkStation();
    if (!ImpersonateSelf(SecurityImpersonation)) return false;
    struct Revert { ~Revert() { revertImpersonation(); } } revert;
    HANDLE raw = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, TRUE, &raw)) return false;
    Handle token(raw);
    TOKEN_PRIVILEGES privileges{};
    privileges.PrivilegeCount = 1;
    privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &privileges.Privileges[0].Luid) ||
        !AdjustTokenPrivileges(raw, FALSE, &privileges, 0, nullptr, nullptr) || GetLastError() != ERROR_SUCCESS)
        return false;
    if (action == "sleep") return SetSuspendState(FALSE, FALSE, FALSE);
    return InitiateSystemShutdownExW(nullptr, nullptr, 0, FALSE, action == "restart",
        SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_FLAG_PLANNED);
}

bool flag(const Json& device, const char* name, bool fallback)
{
    if (!device.contains(name)) return fallback;
    const auto& v = device.at(name);
    if (v == true || v == "true") return true;
    if (v == false || v == "false") return false;
    throw RpcError{-32001, "invalid pairing state"};
}
}

bool pairedInState(const std::filesystem::path& file, std::string_view pem)
{
    try {
        // Sunshine replaces state atomically. Retain a snapshot without blocking its rename.
        const auto openSnapshot = [&] {
            return CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        };
        auto raw = openSnapshot();
        // A short-lived writer or scanner can hold the file open. Re-read the
        // current state after contention, keeping authorization fail-closed.
        for (int attempt = 0; raw == INVALID_HANDLE_VALUE && attempt < 5 &&
             GetLastError() == ERROR_SHARING_VIOLATION; ++attempt) {
            std::this_thread::sleep_for(20ms);
            raw = openSnapshot();
        }
        if (raw == INVALID_HANDLE_VALUE) return false;
        Handle snapshot(raw);
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(raw, &info) || info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT ||
            info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > LineLimit) return false;
        std::string contents(info.nFileSizeLow, '\0');
        DWORD bytes = 0;
        if (!ReadFile(raw, contents.data(), info.nFileSizeLow, &bytes, nullptr) || bytes != contents.size()) return false;
        const auto state = parseFrame(contents);
        const auto& devices = state.at("root").at("named_devices");
        if (!devices.is_array() || pem.empty()) return false;
        bool found = false;
        for (const auto& device : devices) {
            const auto& stored = device.at("cert").get_ref<const std::string&>();
            if (stored != pem) {
                // Existing profiles may contain PEM with Windows line endings.
                if (stored.find('\r') == stored.npos) continue;
                std::string normalized;
                for (size_t i = 0; i < stored.size(); ++i) {
                    if (stored[i] == '\r' && i + 1 < stored.size() && stored[i + 1] == '\n') continue;
                    normalized += stored[i];
                }
                if (normalized != pem) continue;
            }
            if (found || !flag(device, "enabled", true) || flag(device, "aurora_unpaired", false)) return false;
            found = true;
        }
        return found;
    } catch (...) { return false; }
}

struct Server::State {
    explicit State(Options config) : options(std::move(config)), clipboard(options) {}
    Options options;
    ClipboardBridge clipboard;
    Context ctx{nullptr, SSL_CTX_free};
    SOCKET listener = INVALID_SOCKET;
    std::atomic<bool> stopping{false};
    std::thread acceptor;
    unsigned short port = 0;
    bool winsock = false;
    struct Slot {
        SOCKET socket = INVALID_SOCKET;
        std::atomic<bool> revoked{false};
        std::thread worker;
        std::shared_ptr<ClipboardSubscription> subscription;
    };
    std::array<Slot, 32> slots;
    std::mutex connections, subscriptions;

    // Only record fixed labels, a host-generated sequence and numeric RPC status.
    // Polling and file chunks must not push useful events out of the history.
    std::atomic<unsigned long> sequence{0};
    std::mutex historyMutex;
    std::deque<std::string> history;
    bool dirty = false;

    void record(unsigned long serial, const char* event, int code = 0) noexcept
    {
        if (!options.publishDiagnostics) return;
        try {
            SYSTEMTIME t;
            GetLocalTime(&t);
            char line[128];
            std::snprintf(line, sizeof(line), "%04d-%02d-%02d %02d:%02d:%02d.%03d #%lu %s code=%d\n",
                t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, serial, event, code);
            std::lock_guard lock(historyMutex);
            history.emplace_back(line);
            if (history.size() > 128) history.pop_front();
            dirty = true;
        } catch (...) {} // Diagnostics must not stop a connection.
    }

    void publishHistory() noexcept
    {
        if (!options.publishDiagnostics) return;
        try {
            std::string snapshot;
            {
                std::lock_guard lock(historyMutex);
                if (!dirty) return;
                for (const auto& line : history) snapshot += line;
                dirty = false;
            }
            if (options.publishDiagnostics(snapshot)) return;
        } catch (...) {}
        std::lock_guard lock(historyMutex);
        dirty = true;
    }

    void expire()
    {
        std::lock_guard lock(connections);
        std::lock_guard registry(subscriptions);
        for (auto& slot : slots) {
            slot.revoked = true;
            if (slot.subscription) slot.subscription->stopped = true;
            if (slot.socket != INVALID_SOCKET) shutdown(slot.socket, SD_BOTH);
        }
    }

    ~State()
    {
        stopping = true;
        expire();
        if (acceptor.joinable()) acceptor.join();
        if (listener != INVALID_SOCKET) closesocket(listener);
        for (auto& slot : slots) if (slot.worker.joinable()) slot.worker.join();
        publishHistory();
        if (winsock) WSACleanup();
    }

    Json dispatch(ClipboardBridge::Session& session, const std::string& method, const Json& params)
    {
        constexpr auto protocol = "AURORA/AGENT/1";
        if (method == "ping") return {{"protocol", protocol}};
        if (method == "system.capabilities") {
            wchar_t name[MAX_COMPUTERNAME_LENGTH + 1]{};
            DWORD length = sizeof(name) / sizeof(*name);
            if (!GetComputerNameW(name, &length)) throw RpcError{-32000, "hostname unavailable"};
            const auto utf8 = std::filesystem::path(name).u8string();
            return {{"protocol", protocol}, {"hostname", std::string(utf8.begin(), utf8.end())},
                {"os", "windows"}, {"arch", "amd64"}, {"agentVersion", "0.8.0"}, {"displays", Json::array()},
                {"features", {"clipboard", "files", "lockState", "power", "clipboardV3"}}};
        }
        if (method == "system.lockState") {
            const auto snapshot = options.consoleSnapshot();
            // Older peers use "supported" for actions. A read-only observer can
            // still report a known WTS state independently of desktop eligibility.
            Json reply{{"locked", snapshot.locked.value_or(false)},
                       {"sessionStateKnown", snapshot.locked.has_value()},
                       {"supported", snapshot.ordinaryUnlocked() || snapshot.confirmedLockDesktop()}};
            // Preserve the legacy hint without advertising an actionable desktop.
            if (snapshot.lockCurtain())
                reply["lockCurtain"] = true;
            if (snapshot.confirmedLockDesktop() && options.lockFocus) {
                const auto focus = options.lockFocus();
                if (focus.supported) {
                    reply["focusSupported"] = true;
                    reply["passwordFocused"] = focus.passwordFocused;
                }
            }
            return reply;
        }
        if (method == "system.power") {
            const auto action = params.at("action").get<std::string>();
            const bool dry = params.value("dryRun", false);
            if (action != "lock" && action != "sleep" && action != "restart" && action != "shutdown")
                throw RpcError{-32602, "invalid power action"};
            if (!dry && (options.desktopState() == AuroraHostServiceDesktop::Denied || !power(action)))
                throw RpcError{-32000, "power action unavailable"};
            return {{"accepted", true}, {"action", action}};
        }
        if (method == "clipboard.get" || method == "clipboard.set")
            return clipboard.request(session, method, params);
        if (method == "fs.list" || method == "fs.download" || method == "fs.upload") return files(options, method, params);
        if (method.compare(0, 9, "terminal.") == 0) throw RpcError{-32601, "terminal feature disabled"};
        throw RpcError{-32601, "method not found"};
    }

    // A missing id denotes a notification. Envelope/parse errors always terminate the stream.
    Json process(Slot& slot, ClipboardBridge::Session& session, SSL* ssl, const std::string& pem,
                 std::string_view line, bool& fatal, size_t& replyLimit,
                 unsigned long& serial)
    {
        Json reply{{"jsonrpc", "2.0"}, {"id", nullptr}};
        fatal = true;
        int status = 0;
        try {
            if (line.size() > LineLimit) throw RpcError{-32600, "request too large"};
            Json request;
            try { request = parseFrame(line); }
            catch (...) { throw RpcError{-32700, "parse error"}; }
            if (!request.is_object() || request.value("jsonrpc", Json(nullptr)) != "2.0" ||
                !request.contains("method") || !request["method"].is_string() || request["method"] == "" ||
                (request.contains("id") && !(request["id"].is_number() || request["id"].is_string() || request["id"].is_null())) ||
                (request.contains("params") && !(request["params"].is_object() || request["params"].is_array())))
                throw RpcError{-32600, "invalid request"};
            if (!currentLeaf(SSL_get0_peer_certificate(ssl)) || !options.clients.stillPaired(pem) || slot.revoked)
                throw RpcError{-32001, "unauthorized"};
            const auto& method = request["method"].get_ref<const std::string&>();
            if (method == "clipboard.sync") {
                replyLimit = ClipboardFrameLimit;
                if (line.size() >= ClipboardFrameLimit) throw RpcError{-32600, "clipboard frame too large"};
            }
            fatal = false;
            for (const char* label : {"system.capabilities", "system.lockState", "system.power"}) {
                if (method == label) {
                    serial = ++sequence;
                    record(serial, label);
                    break;
                }
            }
            if (request.contains("id")) reply["id"] = request["id"];
            else reply.erase("id");
            const auto params = request.value("params", Json::object());
            if (!params.is_object()) throw RpcError{-32602, "params must be an object"};
            if (method == "clipboard.subscribe" || method == "clipboard.sync")
                reply["result"] = clipboardRpc(slot, pem, method, params);
            else reply["result"] = dispatch(session, method, params);
            if (method == "system.lockState") {
                // Summarize the actual reply without another desktop query or logging its payload.
                const auto& result = reply.at("result");
                const bool locked = result.at("locked").get<bool>();
                const bool supported = result.at("supported").get<bool>();
                const bool known = result.at("sessionStateKnown").get<bool>();
                record(serial, !known ? "state.unknown" :
                    locked ? (supported ? "state.locked" : "state.locked_default") :
                             (supported ? "state.unlocked" : "state.unlocked_desktop_pending"));
            }
        } catch (const RpcError& error) {
            status = error.code;
            reply["error"] = {{"code", error.code}, {"message", error.message}};
        } catch (const Json::exception&) {
            status = -32602;
            reply["error"] = {{"code", -32602}, {"message", "invalid parameters"}};
        }
        if (serial) record(serial, "handled", status);
        else if (fatal) {
            serial = ++sequence;
            record(serial, "rejected", status);
        }
        return reply;
    }


    using Subscription = std::shared_ptr<ClipboardSubscription>;

    Subscription owned(const std::string& token, const std::string& pem)
    {
        std::lock_guard lock(subscriptions);
        for (auto& slot : slots) {
            const auto& sub = slot.subscription;
            if (sub && !sub->stopped && sub->token == token && sub->peer == pem) return sub;
        }
        return {};
    }

    void unsubscribe(Slot& slot)
    {
        Subscription old;
        {
            std::lock_guard lock(subscriptions);
            old = std::move(slot.subscription);
            if (old) old->stopped = true;
        }
        // Closing the pipe scope may block. Release the registry first.
    }

    Json clipboardRpc(Slot& slot, const std::string& pem, const std::string& method, const Json& params)
    {
        if (method == "clipboard.subscribe") {
            if (!params.empty()) throw RpcError{-32602, "invalid subscribe parameters"};
            unsubscribe(slot);
            auto sub = std::make_shared<ClipboardSubscription>(clipboard, pem);
            std::lock_guard lock(subscriptions);
            slot.subscription = sub;
            return {{"ok",true},{"session",sub->token}};
        }
        if (params.value("stop",false)) {
            if (params.size() != 1) throw RpcError{-32602, "invalid stop parameters"};
            unsubscribe(slot);
            return {{"ok",true}};
        }
        if (!slot.subscription || slot.subscription->stopped)
            throw RpcError{-32000, "clipboard subscription required"};
        return slot.subscription->sync(params);
    }

    struct Channel {
        Slot& slot;
        SSL* ssl;
        Clock::time_point deadline;
        std::string input;
        const std::atomic<bool>* cancelled = nullptr;
        const std::atomic<bool>* stopped = nullptr;

        bool read(size_t limit = 16384)
        {
            std::array<char,16384> buf;
            int n = tlsIo(ssl, slot.socket, deadline, [&] {
                return SSL_read(ssl, buf.data(), int(std::min(limit,buf.size())));
            }, &slot.revoked, cancelled, stopped);
            if (n) input.append(buf.data(), n);
            return n > 0;
        }

        bool write(std::string_view data)
        {
            while (!data.empty()) {
                int n = tlsIo(ssl, slot.socket, deadline, [&] {
                    return SSL_write(ssl, data.data(), int(std::min<size_t>(16384,data.size())));
                }, &slot.revoked, cancelled, stopped);
                if (!n) return false;
                data.remove_prefix(n);
            }
            return true;
        }
    };

    bool authorized(Channel& c, const std::string& pem)
    {
        return !c.slot.revoked && currentLeaf(SSL_get0_peer_certificate(c.ssl)) &&
            options.clients.stillPaired(pem);
    }

    void content(Channel& c, const std::string& pem, const aurora::ws::Http& http)
    {
        using aurora::ws::response;
        const bool put = http.method == "PUT";
        const auto id = http.path.substr(11);
        auto sub = owned(http.session,pem);
        auto allowed = [&] {
            return sub && !sub->stopped && authorized(c,pem) &&
                options.serviceSession == WTSGetActiveConsoleSessionId() &&
                options.consoleSnapshot().ordinaryUnlocked();
        };
        auto ticket = allowed() && c.input.size() <= http.length ?
            sub->claim(id,put,http.length) : nullptr;
        if (!ticket) {
            c.write(response(403,0));
            return;
        }
        c.cancelled = &ticket->cancelled;
        c.stopped = &sub->stopped;
        bool sent = false;
        if (ticket->png) c.deadline = Clock::now() + 60s;
        try {
            uint64_t offset = 0;
            do {
                if (!allowed()) throw RpcError{-32001,"unauthorized"};
                if (put) {
                    const auto count = ticket->png ? size_t(ticket->size) :
                        size_t(std::min<uint64_t>(ticket->size-offset, ClipboardFileBlock));
                    c.input.reserve(count);
                    while (c.input.size() < count)
                        if (!c.read(count-c.input.size())) throw RpcError{-32000,"short upload"};
                    if (!allowed() || !sub->upload(ticket,offset,c.input)) break;
                    offset += c.input.size();
                    c.input.clear();
                } else {
                    auto bytes = ticket->size ? sub->download(ticket,offset) : std::string{};
                    if (!allowed()) break;
                    if (!sent) {
                        sent = true;
                        if (!c.write(response(200,ticket->size))) break;
                    }
                    if (!c.write(bytes)) break;
                    offset += bytes.size();
                }
                if (offset == ticket->size) {
                    if (put && allowed()) {
                        auto body = Json{{"ok",true},{"applied",id}}.dump();
                        sent = true;
                        c.write(response(200,body.size(),true) + body);
                    }
                    return;
                }
                c.deadline = Clock::now() + RequestTimeout;
            } while (true);
        } catch (...) {
            // Never append an error document to a partially sent binary body.
        }
        c.cancelled = nullptr;
        c.stopped = nullptr;
        sub->abort(ticket);
        if (!sent && allowed()) {
            const std::string body = R"({"ok":false})";
            c.write(put ? response(200,body.size(),true) + body : response(409,0));
        }
    }

    void websocket(Channel& c, const std::string& pem, ClipboardBridge::Session& session)
    {
        namespace ws = aurora::ws;
        ws::Reader reader(true);
        auto& slot = c.slot;
        auto nextPoll = Clock::now() + 150ms;
        bool fragmented = false;
        bool partial = !c.input.empty();
        if (!partial) c.deadline = Clock::now() + IdleTimeout;
        while (!slot.revoked && Clock::now() < c.deadline) {
            if (slot.subscription && Clock::now() >= nextPoll) {
                if (!authorized(c,pem)) return;
                Json event;
                try {
                    if (slot.subscription->stopped || !options.consoleSnapshot().ordinaryUnlocked() ||
                        options.serviceSession != WTSGetActiveConsoleSessionId()) throw RpcError{-32000,"subscription ended"};
                    event = slot.subscription->poll();
                } catch (...) {
                    unsubscribe(slot);
                    event = {{"ok",false},{"cancel",true}};
                }
                nextPoll = Clock::now() + 150ms;
                if (!event.is_null()) {
                    Json message{{"jsonrpc","2.0"},{"method","clipboard.changed"},{"params",event}};
                    const auto saved = c.deadline;
                    c.deadline = std::min(saved,Clock::now()+RequestTimeout);
                    if (!authorized(c,pem) || !c.write(ws::frame(1,message.dump()))) return;
                    c.deadline = saved;
                }
            }
            size_t used = 0;
            int opcode = 0;
            std::string payload;
            auto status = reader.next(c.input,used,opcode,payload);
            if (status == ws::Status::Error) return;
            if (status == ws::Status::More) {
                if (c.input.size() > LineLimit + 14) return;
                auto wake = slot.subscription ? std::min(nextPoll,c.deadline) : c.deadline;
                if (!SSL_pending(c.ssl) && !waitSocket(slot.socket,false,wake,&slot.revoked)) continue;
                if (!partial) {
                    partial = true;
                    c.deadline = Clock::now() + RequestTimeout;
                }
                if (!c.read()) return;
                continue;
            }
            c.input.erase(0,used);
            if (opcode == 0) { fragmented = true; continue; }
            if (opcode == 8) { c.write(ws::frame(8,payload)); return; }
            if (opcode == 9) {
                if (!c.write(ws::frame(10,payload))) return;
            } else if (opcode == 1) {
                fragmented = false;
                bool fatal;
                unsigned long serial = 0;
                size_t limit = LineLimit;
                auto reply = process(slot,session,c.ssl,pem,payload,fatal,limit,serial);
                if (reply.contains("id")) {
                    auto wire = reply.dump();
                    if (wire.size() > limit || !c.write(ws::frame(1,wire))) {
                        if (serial) record(serial,"reply.write_failed");
                        return;
                    }
                    if (serial) record(serial,"reply.written");
                } else if (serial) record(serial,"notification.no_reply");
                if (fatal) return;
            } else if (opcode != 10) return;
            if (fragmented) continue;
            partial = !c.input.empty();
            c.deadline = Clock::now() + (partial ? RequestTimeout : IdleTimeout);
        }
    }

    void serve(Slot& slot)
    {
        const SOCKET socket = slot.socket;
        Ssl ssl(SSL_new(ctx.get()), SSL_free);
        if (!ssl || !SSL_set_fd(ssl.get(), static_cast<int>(socket)) ||
            !tlsIo(ssl.get(), socket, Clock::now() + RequestTimeout, [&] { return SSL_accept(ssl.get()); },
                   &slot.revoked)) return;
        const auto pem = peerPem(ssl.get());
        if (pem.empty() || !options.clients.authorizeNewConnection(pem) || !options.clients.stillPaired(pem)) return;
        record(++sequence, "paired");
        ClipboardBridge::Session session{clipboard, slot.revoked};
        namespace ws = aurora::ws;
        Channel c{slot, ssl.get(), Clock::now() + RequestTimeout, {}};
        ws::Http http;
        size_t used = 0;
        ws::Status status;
        do {
            if (!c.read()) return;
            status = ws::parseHttp(c.input, http, used);
        } while (status == ws::Status::More);
        if (status != ws::Status::Ready || http.status || !authorized(c,pem)) return;
        c.input.erase(0,used);
        if (http.method == "GET" && http.path == "/rpc") {
            if (c.write(ws::upgradeResponse(http.key))) websocket(c,pem,session);
        } else if ((http.method == "GET" || http.method == "PUT") && http.path.size() == 47) {
            content(c,pem,http);
        }
        SSL_shutdown(ssl.get());
    }

    void acceptLoop()
    {
        auto nextPublish = Clock::now();
        record(++sequence, "listening");
        while (!stopping) {
            if (Clock::now() >= nextPublish) {
                publishHistory();
                nextPublish = Clock::now() + 1s;
            }
            if (!waitSocket(listener, false, Clock::now() + 100ms)) continue;
            SOCKET socket = accept(listener, nullptr, nullptr);
            if (socket == INVALID_SOCKET) continue;
            std::lock_guard lock(connections);
            auto slot = std::find_if(slots.begin(), slots.end(), [](const Slot& s) { return s.socket == INVALID_SOCKET; });
            u_long nonblocking = 1;
            if (stopping || slot == slots.end() || ioctlsocket(socket, FIONBIO, &nonblocking)) {
                closesocket(socket);
                continue;
            }
            if (slot->worker.joinable()) slot->worker.join();
            slot->socket = socket;
            slot->revoked = false;
            try {
                slot->worker = std::thread([this, slot] {
                    try { serve(*slot); } catch (...) { /* A failed request closes this connection. */ }
                    unsubscribe(*slot);
                    std::lock_guard done(connections);
                    closesocket(slot->socket);
                    slot->socket = INVALID_SOCKET;
                });
            } catch (...) {
                closesocket(socket);
                slot->socket = INVALID_SOCKET;
            }
        }
    }
};

Server::Server(Options options) : state_(std::make_unique<State>(std::move(options))) {}
Server::~Server() = default;
void Server::notifyGrantsExpired() { state_->expire(); }
unsigned short Server::port() const { return state_->port; }

bool Server::start()
{
    auto& s = *state_;
    WSADATA wsa{};
    if (s.winsock || !s.options.clients.authorizeNewConnection || !s.options.clients.stillPaired ||
        s.options.ownerSid.empty() || WSAStartup(MAKEWORD(2, 2), &wsa)) return false;
    s.winsock = true;
    s.ctx.reset(SSL_CTX_new(TLS_server_method()));
    auto* ctx = s.ctx.get();
    if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION)) return false;
    SSL_CTX_set_options(ctx, SSL_OP_NO_TICKET | SSL_OP_NO_RENEGOTIATION);
    SSL_CTX_set_session_cache_mode(ctx, SSL_SESS_CACHE_OFF);
    SSL_CTX_set_num_tickets(ctx, 0);
    SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, verifyPeer);
    const auto credentials = s.options.profile / L"credentials";
    const auto cert = (credentials / L"cacert.pem").u8string();
    const auto key = (credentials / L"cakey.pem").u8string();
    if (SSL_CTX_use_certificate_chain_file(ctx, std::string(cert.begin(), cert.end()).c_str()) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, std::string(key.begin(), key.end()).c_str(), SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(ctx) != 1 || !s.clipboard.start()) return false;
    const auto listenOn = [&](int family) {
        const auto listener = socket(family, SOCK_STREAM, IPPROTO_TCP);
        if (listener == INVALID_SOCKET) return false;
        sockaddr_storage endpoint{};
        int size;
        if (family == AF_INET6) {
            DWORD v6Only = 0;
            if (setsockopt(listener, IPPROTO_IPV6, IPV6_V6ONLY,
                           reinterpret_cast<const char*>(&v6Only), sizeof(v6Only))) {
                closesocket(listener);
                return false;
            }
            auto &address = reinterpret_cast<sockaddr_in6 &>(endpoint);
            address.sin6_family = AF_INET6;
            address.sin6_port = htons(s.options.port);
            size = sizeof(address);
        } else {
            auto &address = reinterpret_cast<sockaddr_in &>(endpoint);
            address.sin_family = AF_INET;
#ifdef AURORA_COMPANION_TEST
            address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#endif
            address.sin_port = htons(s.options.port);
            size = sizeof(address);
        }
        BOOL exclusive = TRUE;
        u_long nonblocking = 1;
        if (setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) ||
            ioctlsocket(listener, FIONBIO, &nonblocking) ||
            bind(listener, reinterpret_cast<sockaddr*>(&endpoint), size) || listen(listener, 32) ||
            getsockname(listener, reinterpret_cast<sockaddr*>(&endpoint), &size)) {
            closesocket(listener);
            return false;
        }
        s.listener = listener;
        s.port = ntohs(family == AF_INET6 ? reinterpret_cast<sockaddr_in6 &>(endpoint).sin6_port
                                        : reinterpret_cast<sockaddr_in &>(endpoint).sin_port);
        return true;
    };
#ifdef AURORA_COMPANION_TEST
    if (!listenOn(AF_INET)) return false;
#else
    if (!listenOn(AF_INET6) && !listenOn(AF_INET)) return false;
#endif
    s.acceptor = std::thread(&State::acceptLoop, &s);
    return true;
}

namespace {
std::mutex serviceMutex;
std::unique_ptr<Server> service;
}
bool startService(Options options)
{
    std::lock_guard lock(serviceMutex);
    if (service) return true;
    try {
        auto server = std::make_unique<Server>(std::move(options));
        if (!server->start()) return false;
        service = std::move(server);
        return true;
    } catch (const std::exception&) { return false; }
}
void stopService()
{
    std::unique_ptr<Server> retired;
    std::lock_guard lock(serviceMutex);
    retired = std::move(service);
    // retired joins workers after lock release (including workers in Sunshine authorization).
}
}
void auroraHostCompanionExpireGrants()
{
    using namespace Aurora::Companion;
    std::lock_guard lock(serviceMutex);
    if (service) service->notifyGrantsExpired();
}
#else
void auroraHostCompanionExpireGrants() {}
#endif
