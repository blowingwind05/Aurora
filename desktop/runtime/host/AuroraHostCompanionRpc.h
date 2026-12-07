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
#include <chrono>
#include <mutex>
#include <thread>

namespace Aurora::Companion {
using Json = nlohmann::json;
using HostService::Handle;
using Clock = std::chrono::steady_clock;
constexpr size_t ChunkLimit = 256 * 1024;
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
    Json request(const std::string& method, const Json& params);
private:
    void listen();
    bool clientAllowed();
    const Options& options_;
    Handle pipe_, stop_, reconnect_;
    std::thread listener_;
    std::timed_mutex mutex_;
    bool connected_ = false;
    uint64_t nextId_ = 0;
};
}
#endif
