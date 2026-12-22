// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include "AuroraHostCompanion.h"
#include "AuroraHostServiceSecurity.h"
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

namespace Aurora::Companion {
using Json = nlohmann::json;
using HostService::Handle;
using Clock = std::chrono::steady_clock;
constexpr size_t ChunkLimit = 256 * 1024;
constexpr size_t ClipboardFileBlock = 1024 * 1024;
constexpr size_t ClipboardPngLimit = 32 * 1024 * 1024;
constexpr size_t ClipboardFrameLimit = 3 * 1024 * 1024;
constexpr size_t LineLimit = 4 * 1024 * 1024;

struct RpcError { int code; std::string message; };
inline Json parseFrame(std::string_view line)
{
    if (line.find('\0') != line.npos) throw RpcError{-32700, "invalid JSON byte"};
    return Json::parse(line.begin(), line.end(), [](int depth, Json::parse_event_t, Json&) {
        if (depth > 64) throw RpcError{-32700, "JSON nesting limit exceeded"};
        return true;
    });
}
inline void revertImpersonation()
{
    if (!RevertToSelf()) std::terminate();
}
inline bool tokenMatches(HANDLE token, const std::wstring& sid)
{
    alignas(TOKEN_USER) unsigned char buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size;
    if (!GetTokenInformation(token, TokenUser, buffer, sizeof(buffer), &size)) return false;
    PSID expected = nullptr;
    if (!ConvertStringSidToSidW(sid.c_str(), &expected)) return false;
    const bool match = EqualSid(expected, reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid);
    LocalFree(expected);
    return match;
}
Json files(const Options& options, const std::string& method, const Json& params);
class ClipboardBridge {
public:
    explicit ClipboardBridge(const Options& options) : options_(options) {}
    ~ClipboardBridge();
    bool start();
    struct Session {
        ClipboardBridge& bridge;
        const std::atomic<bool>& revoked;
        bool binary = false;
        uint64_t scope = 0, generation = 0;
        ~Session();
    };
    Json request(Session& session, const std::string& method, const Json& params,
                 std::string_view body = {}, std::string* received = nullptr, size_t limit = 0);
private:
    void listen();
    bool clientAllowed();
    const Options& options_;
    Handle pipe_, stop_, reconnect_;
    std::thread listener_;
    std::timed_mutex mutex_;
    bool connected_ = false;
    uint64_t nextId_ = 0, generation_ = 0;
};

// One WSS owner, with short-lived HTTPS workers borrowing its pipe scope.
// Never hold the scope lock across network I/O.
class ClipboardSubscription {
public:
    struct Transfer {
        std::string id;
        uint64_t size;
        bool upload, png;
        bool pulled = false, started = false, drained = false;
        std::atomic<bool> cancelled{false};
    };
    using Ticket = std::shared_ptr<Transfer>;
    const std::string peer, token;
    std::atomic<bool> stopped{false};

    ClipboardSubscription(ClipboardBridge& bridge, std::string pem);
    Json sync(Json params);
    Json poll();
    Ticket claim(const std::string& id, bool upload, uint64_t length);
    std::string download(const Ticket& ticket, uint64_t offset);
    bool upload(const Ticket& ticket, uint64_t offset, const std::string& bytes);
    void abort(const Ticket& ticket);

private:
    ClipboardBridge::Session scope_;
    std::mutex mutex_;
    Ticket active_;
    Json notification_;
    void clear();
    Json exchange(const Json& params, std::string_view body = {},
                  std::string* received = nullptr, size_t limit = 0);
    void changed(Json result);
};
}
#endif
