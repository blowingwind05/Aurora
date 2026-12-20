// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#include "AuroraHostCompanionRpc.h"
#include <ws2tcpip.h>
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

bool waitSocket(SOCKET socket, bool writing, Clock::time_point deadline)
{
    const auto left = std::chrono::duration_cast<std::chrono::microseconds>(deadline - Clock::now()).count();
    if (left <= 0) return false;
    fd_set set;
    FD_ZERO(&set);
    FD_SET(socket, &set);
    timeval timeout{static_cast<long>(left / 1000000), static_cast<long>(left % 1000000)};
    return select(0, writing ? nullptr : &set, writing ? &set : nullptr, nullptr, &timeout) == 1;
}

template<class Operation>
int tlsIo(SSL* ssl, SOCKET socket, Clock::time_point deadline, Operation operation)
{
    while (Clock::now() < deadline) {
        ERR_clear_error();
        const int result = operation();
        if (result > 0) return result;
        const auto error = SSL_get_error(ssl, result);
        if ((error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) ||
            !waitSocket(socket, error == SSL_ERROR_WANT_WRITE, deadline)) break;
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
    };
    std::array<Slot, 32> slots;
    std::mutex connections;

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
        for (auto& slot : slots) {
            slot.revoked = true;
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

    Json dispatch(const std::string& method, const Json& params)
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
                {"features", {"clipboard", "files", "lockState", "power"}}};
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
        if (method == "clipboard.get" || method == "clipboard.set") return clipboard.request(method, params);
        if (method == "fs.list" || method == "fs.download" || method == "fs.upload") return files(options, method, params);
        if (method.compare(0, 9, "terminal.") == 0) throw RpcError{-32601, "terminal feature disabled"};
        throw RpcError{-32601, "method not found"};
    }

    // A missing id denotes a notification. Envelope/parse errors always terminate the stream.
    Json process(Slot& slot, SSL* ssl, const std::string& pem, std::string_view line, bool& fatal,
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
            fatal = false;
            const auto& method = request["method"].get_ref<const std::string&>();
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
            reply["result"] = dispatch(method, params);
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

    void serve(Slot& slot)
    {
        const SOCKET socket = slot.socket;
        Ssl ssl(SSL_new(ctx.get()), SSL_free);
        if (!ssl || !SSL_set_fd(ssl.get(), static_cast<int>(socket)) ||
            !tlsIo(ssl.get(), socket, Clock::now() + RequestTimeout, [&] { return SSL_accept(ssl.get()); })) return;
        const auto pem = peerPem(ssl.get());
        if (pem.empty() || !options.clients.authorizeNewConnection(pem) || !options.clients.stillPaired(pem)) return;
        record(++sequence, "paired");
        std::string input;
        size_t scan = 0;
        auto deadline = Clock::now() + IdleTimeout;
        std::array<char, 16384> buf;
        while (!slot.revoked) {
            const auto end = input.find('\n', scan);
            if (end == input.npos && input.size() <= LineLimit) {
                if (input.empty()) {
                    if (!SSL_has_pending(ssl.get()) && !waitSocket(socket, false, deadline)) return;
                    deadline = Clock::now() + RequestTimeout;
                }
                const int n = tlsIo(ssl.get(), socket, deadline, [&] {
                    return SSL_read(ssl.get(), buf.data(), static_cast<int>(buf.size()));
                });
                if (!n) return;
                scan = input.size();
                input.append(buf.data(), n);
                continue;
            }
            if (Clock::now() >= deadline) return;
            bool fatal;
            unsigned long serial = 0;
            auto reply = process(slot, ssl.get(), pem, std::string_view(input).substr(0, end), fatal, serial);
            if (reply.contains("id")) {
                auto wire = reply.dump() + '\n';
                if (wire.size() > LineLimit + 1 || slot.revoked) {
                    if (serial) record(serial, "reply.skipped");
                    return;
                }
                for (size_t at = 0; at < wire.size();) {
                    const auto n = tlsIo(ssl.get(), socket, deadline, [&] {
                        return SSL_write(ssl.get(), wire.data() + at, static_cast<int>(wire.size() - at));
                    });
                    if (!n) {
                        if (serial) record(serial, "reply.write_failed");
                        return;
                    }
                    at += n;
                }
                // This is a local TLS write, never an acknowledgement by the caller.
                if (serial) record(serial, "reply.written");
            } else if (serial) {
                record(serial, "notification.no_reply");
            }
            if (fatal) { SSL_shutdown(ssl.get()); return; }
            input.erase(0, end + 1);
            scan = 0;
            deadline = Clock::now() + (input.empty() ? IdleTimeout : RequestTimeout);
        }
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
