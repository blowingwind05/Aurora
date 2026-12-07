// SPDX-License-Identifier: GPL-3.0-only
#ifdef _WIN32
#include "AuroraHostCompanionRpc.h"
#include <winternl.h>
#include <openssl/evp.h>
#include <algorithm>
#include <limits>
#include <vector>

namespace Aurora::Companion {
namespace {
namespace fs = std::filesystem;
const RpcError badPath{-32602, "invalid or unavailable share path"};
const RpcError badChunk{-32602, "invalid offset or chunk"};
const RpcError fileError{-32000, "file operation failed"};

class ShareUser {
public:
    explicit ShareUser(const Options& options)
    {
#ifdef AURORA_COMPANION_TEST
        if (!options.testShare.empty()) { root = options.testShare; return; }
#endif
        HANDLE raw = nullptr;
        if (options.serviceSession != WTSGetActiveConsoleSessionId() ||
            !WTSQueryUserToken(options.serviceSession, &raw)) throw badPath;
        Handle token(raw);
        if (!tokenMatches(token.get(), options.ownerSid)) throw badPath;
        PWSTR path = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DONT_VERIFY, token.get(), &path))) throw badPath;
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> downloads(path, CoTaskMemFree);
        root = fs::path(path) / L"AuroraShare";
        if (!ImpersonateLoggedOnUser(token.get())) throw badPath;
        impersonating_ = true;
    }
    ~ShareUser() { if (impersonating_) revertImpersonation(); }
    fs::path root;
private:
    bool impersonating_ = false;
};

bool validName(const std::wstring& name)
{
    if (name.empty() || name.size() > 255 || name.back() == L'.' || name.back() == L' ' ||
        name.find_first_of(L":*?\"<>|/\\") != name.npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; })) return false;
    auto base = name.substr(0, name.find(L'.'));
    while (!base.empty() && base.back() == L' ') base.pop_back();
    for (auto& ch : base) if (ch >= L'a' && ch <= L'z') ch -= L'a' - L'A';
    if (base == L"CON" || base == L"CONIN$" || base == L"CONOUT$" || base == L"NUL" ||
        base == L"AUX" || base == L"PRN") return false;
    return !(base.size() == 4 && (base.compare(0, 3, L"COM") == 0 || base.compare(0, 3, L"LPT") == 0) &&
        std::wstring_view(L"0123456789\u00b9\u00b2\u00b3").find(base.back()) != std::wstring_view::npos);
}

// Use one NT relative component at a time. Never reopen a checked name by absolute path.
enum class Node { Ancestor, Directory, File, Upload };
Handle child(HANDLE parent, const std::wstring& name, Node kind, bool create = false)
{
    const bool ancestor = kind == Node::Ancestor;
    const bool directory = ancestor || kind == Node::Directory;
    if (!validName(name)) throw badPath;
    UNICODE_STRING component{};
    component.Buffer = const_cast<PWSTR>(name.data());
    component.Length = component.MaximumLength = static_cast<USHORT>(name.size() * sizeof(wchar_t));
    OBJECT_ATTRIBUTES attributes{};
    InitializeObjectAttributes(&attributes, &component, OBJ_CASE_INSENSITIVE | OBJ_DONT_REPARSE, parent, nullptr);
    IO_STATUS_BLOCK status{};
    HANDLE raw = nullptr;
    const ULONG flags = FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
        (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE);
    const ACCESS_MASK access = ancestor ? FILE_TRAVERSE | FILE_READ_ATTRIBUTES : GENERIC_READ;
    const auto sharing = ancestor ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : FILE_SHARE_READ;
    if (NtCreateFile(&raw, access | SYNCHRONIZE | (kind == Node::Upload ? GENERIC_WRITE : 0),
        &attributes, &status, nullptr, FILE_ATTRIBUTE_NORMAL, sharing,
        create ? FILE_OPEN_IF : FILE_OPEN, flags, nullptr, 0) < 0) throw badPath;
    Handle result(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        GetFileType(raw) != FILE_TYPE_DISK || (!directory && info.nNumberOfLinks != 1)) throw badPath;
    return result;
}

Json entries(HANDLE parent, const std::string& relative)
{
    Json list = Json::array();
    alignas(FILE_ID_BOTH_DIR_INFO) char buffer[16384];
    size_t budget = 0;
    while (GetFileInformationByHandleEx(parent, FileIdBothDirectoryInfo, buffer, sizeof(buffer))) {
        auto item = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(buffer);
        for (;;) {
            std::wstring wide(item->FileName, item->FileNameLength / sizeof(wchar_t));
            if (!(item->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && validName(wide)) {
                const auto utf8 = fs::path(wide).u8string();
                const std::string name(utf8.begin(), utf8.end());
                Json entry{{"name", name}, {"path", relative.empty() ? name : relative + "/" + name},
                    {"isDir", bool(item->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)}, {"size", item->EndOfFile.QuadPart},
                    {"modTime", item->LastWriteTime.QuadPart / 10000000 - 11644473600LL}};
                budget += entry.dump().size() + 1;
                if (list.size() >= 4096 || budget > LineLimit - 1024) throw RpcError{-32000, "directory exceeds entry limit"};
                list.push_back(std::move(entry));
            }
            if (!item->NextEntryOffset) break;
            item = reinterpret_cast<const FILE_ID_BOTH_DIR_INFO*>(
                reinterpret_cast<const char*>(item) + item->NextEntryOffset);
        }
    }
    if (GetLastError() != ERROR_NO_MORE_FILES) throw fileError;
    return {{"entries", std::move(list)}};
}

std::string base64(const std::string& data)
{
    std::string result(4 * ((data.size() + 2) / 3) + 1, '\0');
    int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(result.data()),
        reinterpret_cast<const unsigned char*>(data.data()), static_cast<int>(data.size()));
    result.resize(n);
    return result;
}

std::string decode(const Json& value)
{
    const auto& encoded = value.get_ref<const std::string&>();
    if (encoded.empty()) return {};
    if (encoded.size() % 4 || encoded.size() > 4 * ((ChunkLimit + 2) / 3)) throw badChunk;
    std::string data(3 * (encoded.size() / 4), '\0');
    const int bytes = EVP_DecodeBlock(reinterpret_cast<unsigned char*>(data.data()),
        reinterpret_cast<const unsigned char*>(encoded.data()), static_cast<int>(encoded.size()));
    const int padding = int(encoded.back() == '=') + int(encoded[encoded.size() - 2] == '=');
    if (bytes < padding || static_cast<size_t>(bytes - padding) > ChunkLimit) throw badChunk;
    data.resize(bytes - padding);
    if (base64(data) != encoded) throw badChunk;
    return data;
}

int64_t integer(const Json& params, const char* key, int64_t fallback)
{
    if (!params.contains(key)) return fallback;
    const auto& v = params.at(key);
    if (!v.is_number_integer() || v < 0 || v > 9007199254740991LL) throw badChunk;
    return v.get<int64_t>();
}
}

Json files(const Options& options, const std::string& method, const Json& params)
{
    const bool listing = method == "fs.list", writing = method == "fs.upload";
    auto path = params.value("path", std::string{});
    if (path.size() > 4096) throw badPath;
    std::replace(path.begin(), path.end(), '\\', '/');
    if (listing && path == ".") path.clear();
    if ((!listing && path.empty()) || (!path.empty() && (path.front() == '/' || path.back() == '/')) ||
        path.find("//") != path.npos) throw badPath;
    std::vector<std::wstring> parts;
    for (const auto& part : fs::u8path(path)) {
        if (!validName(part.native())) throw badPath;
        parts.push_back(part.native());
    }
    const auto offset = integer(params, "offset", 0), limit = integer(params, "maxBytes", 65536);
    if (limit < 1 || limit > static_cast<int64_t>(ChunkLimit)) throw badChunk;
    const bool truncate = params.value("truncate", false);
    if (truncate && offset) throw badChunk;
    std::string data;
    if (writing) data = decode(params.at("dataBase64"));

    ShareUser user(options);
    const auto volume = user.root.root_path();
    if (!user.root.is_absolute() || volume.native().size() != 3 || GetDriveTypeW(volume.c_str()) != DRIVE_FIXED)
        throw badPath;
    HANDLE raw = CreateFileW(volume.c_str(), FILE_TRAVERSE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (raw == INVALID_HANDLE_VALUE) throw badPath;
    std::vector<Handle> parents;
    parents.emplace_back(raw);
    const auto relativeRoot = user.root.relative_path();
    for (auto it = relativeRoot.begin(); it != relativeRoot.end(); ++it) {
        const auto next = std::next(it);
        const bool share = next == relativeRoot.end();
        const bool downloads = !share && std::next(next) == relativeRoot.end();
        parents.push_back(child(parents.back().get(), it->native(), share ? Node::Directory : Node::Ancestor, share || downloads));
    }
    for (size_t i = 0; i < parts.size() - (listing ? 0 : 1); ++i)
        parents.push_back(child(parents.back().get(), parts[i], Node::Directory));
    if (listing) return entries(parents.back().get(), path);
    auto file = child(parents.back().get(), parts.back(), writing ? Node::Upload : Node::File, writing && offset == 0);
    LARGE_INTEGER size{}, position{};
    position.QuadPart = offset;
    if (!GetFileSizeEx(file.get(), &size) || offset > size.QuadPart ||
        !SetFilePointerEx(file.get(), position, nullptr, FILE_BEGIN)) throw badChunk;
    DWORD count = 0;
    if (writing) {
        if ((truncate && !SetEndOfFile(file.get())) ||
            !WriteFile(file.get(), data.data(), static_cast<DWORD>(data.size()), &count, nullptr) ||
            count != data.size() || !FlushFileBuffers(file.get()) || !GetFileSizeEx(file.get(), &size)) throw fileError;
        return {{"written", count}, {"totalSize", size.QuadPart}};
    }
    data.resize(static_cast<size_t>(limit));
    if (!ReadFile(file.get(), data.data(), static_cast<DWORD>(limit), &count, nullptr)) throw fileError;
    data.resize(count);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int digestSize = 0;
    if (!EVP_Digest(data.data(), data.size(), digest, &digestSize, EVP_sha256(), nullptr)) throw fileError;
    constexpr char hex[] = "0123456789abcdef";
    std::string hash;
    for (unsigned int i = 0; i < digestSize; ++i) {
        hash += hex[digest[i] >> 4];
        hash += hex[digest[i] & 15];
    }
    return {{"offset", offset}, {"dataBase64", base64(data)}, {"size", count}, {"totalSize", size.QuadPart},
        {"eof", offset + count >= size.QuadPart}, {"sha256", hash}, {"sha256Scope", "chunk"}};
}
}
#endif
