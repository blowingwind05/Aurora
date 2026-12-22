// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraHostCompanionRpc.h"
#include <atomic>
#include <fstream>
#include <iostream>

using namespace Aurora::Companion;
bool auroraHostProfileReady() { return true; }

namespace {
void check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

void configTests(const std::filesystem::path& profile)
{
    const std::string pins =
        "port = 48989\naddress_family = both\norigin_web_ui_allowed = pc\nlan_encryption_mode = 2\nwan_encryption_mode = 2\n"
        "upnp = disabled\nsystem_tray = disabled\ncert = credentials/cacert.pem\npkey = credentials/cakey.pem\n"
        "file_state = sunshine_state.json\ncredentials_file = account.json\nfile_apps = apps.json\nlog_path = sunshine.log\n";
    auto input = std::string("  encoder = nvenc\r\nadapter_name = GPU 2\noutput_name = display\n"
        "nvenc_preset = 4\naudio_sink = Speakers\nkey_rightalt_to_key_win = enabled\n"
        "port = 1\nport = 2\nupnp = enabled\ncredentials_file = invalid\ncert = invalid\nfile_apps = invalid\n"
        "cmd = invalid\nglobal_prep_cmd = invalid\nexternal_ip = invalid\nunknown = invalid\n"
        "sw_tune = [\nfps = bad\rvalue\nadapter_name = duplicate\n");
    const auto sanitized = sanitizeServiceSunshineConfig(input);
    check(sanitized == pins + "encoder = nvenc\nadapter_name = GPU 2\noutput_name = display\nnvenc_preset = 4\n"
        "audio_sink = Speakers\nkey_rightalt_to_key_win = enabled\n", "sanitizer");
    check(sanitizeServiceSunshineConfig("") == pins && sanitizeServiceSunshineConfig(sanitized) == sanitized,
          "missing or duplicate pins");
    for (const auto key : {"capture", "virtual_sink", "amd_quality", "qsv_preset", "fps", "hevc_mode", "av1_mode"}) {
        const auto setting = std::string(key) + " = 1\n";
        check(sanitizeServiceSunshineConfig(setting) == pins + setting, key);
    }
    const std::wstring_view nobody;
    const auto approved = [&](const wchar_t* sddl) {
        PSECURITY_DESCRIPTOR sd = nullptr;
        check(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sd, nullptr),
              "parse fixture descriptor");
        std::unique_ptr<void, decltype(&LocalFree)> holder(sd, LocalFree);
        PSID owner = nullptr;
        PACL acl = nullptr;
        BOOL present, defaulted;
        check(GetSecurityDescriptorOwner(sd, &owner, &defaulted) &&
              GetSecurityDescriptorDacl(sd, &present, &acl, &defaulted) && present, "read fixture descriptor");
        return Aurora::HostService::approvedAccess(owner, acl, GENERIC_WRITE | GENERIC_ALL, &nobody);
    };
    check(approved(Aurora::HostService::PrivateConfigAcl), "SYSTEM/Administrators-only ACL");
    check(!approved(L"O:SYD:P(A;;FA;;;SY)(A;;GR;;;BU)"), "Users read ACE");
    check(!approved(L"O:SYD:P(A;;FA;;;SY)(A;OIIO;GR;;;BU)"), "Users inherited read ACE");
    check(!approved(L"O:BUD:P(A;;FA;;;SY)"), "untrusted owner");
    const auto path = profile / (std::to_wstring(GetCurrentProcessId()) + L"-readable.conf");
    PSECURITY_DESCRIPTOR sd = nullptr;
    check(ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGW;;;WD)",
          SDDL_REVISION_1, &sd, nullptr), "create test file DACL");
    SECURITY_ATTRIBUTES security{sizeof(security), sd, FALSE};
    const auto raw = CreateFileW(path.c_str(), GENERIC_WRITE, 0, &security, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    LocalFree(sd);
    check(raw != INVALID_HANDLE_VALUE, "create readable test file");
    CloseHandle(raw);
    check(!Aurora::HostService::protectedPath(path, false, &nobody), "user-owned config passed privileged ACL check");
}

void sessionFlagTests()
{
    using Aurora::HostService::sessionLockFlag;
    WTSINFOEXW info{};
    info.Level = 1;
    auto& detail = info.Data.WTSInfoExLevel1;
    detail.SessionId = 7;
    detail.SessionState = WTSActive;
    detail.SessionFlags = WTS_SESSIONSTATE_LOCK;
    check(sessionLockFlag(&info, sizeof(info), 7) == true, "locked console");
    detail.SessionFlags = WTS_SESSIONSTATE_UNLOCK;
    check(sessionLockFlag(&info, sizeof(info), 7) == false, "unlocked console");
    check(!sessionLockFlag(nullptr, 0, 7), "missing session info");
    check(!sessionLockFlag(&info, sizeof(info) - 1, 7), "truncated session info");
    check(!sessionLockFlag(&info, sizeof(info), 8), "different session");
    detail.SessionState = WTSDisconnected;
    check(!sessionLockFlag(&info, sizeof(info), 7), "disconnected session");
    detail.SessionState = WTSActive;
    detail.SessionFlags = -1;
    check(!sessionLockFlag(&info, sizeof(info), 7), "unknown flag");
    detail.SessionFlags = WTS_SESSIONSTATE_UNLOCK;
    info.Level = 2;
    check(!sessionLockFlag(&info, sizeof(info), 7), "unexpected structure version");
}

void pairingSnapshotTests(const std::filesystem::path& profile)
{
    const auto path = profile / L"pairing-snapshot-fixture.json";
    constexpr auto pem = "paired fixture certificate";
    const auto record = Json{{"root", {{"named_devices", Json::array({{{"cert", pem}}})}}}}.dump();
    const auto writer = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    check(writer != INVALID_HANDLE_VALUE, "open fixture for an exclusive write");
    Handle exclusive(writer);
    DWORD bytes = 0;
    check(WriteFile(writer, record.data(), static_cast<DWORD>(record.size()), &bytes, nullptr) && bytes == record.size(), "write pairing snapshot");
    std::thread release([exclusive = std::move(exclusive)]() mutable {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        exclusive.reset();
    });
    const bool authorized = pairedInState(path, pem);
    release.join();
    check(authorized && !pairedInState(path, "other certificate"), "read fresh paired state after temporary sharing conflict");
    std::filesystem::remove(path);
}
}

int main(int argc, char** argv)
try {
    check(argc >= 2, "profile argument required");
    const auto serviceFocus = auroraHostServiceLockFocus();
    check(!serviceFocus.supported && !serviceFocus.passwordFocused, "focus unavailable outside service mode");
    Options options;
    options.profile = std::filesystem::absolute(argv[1]);
    options.publishDiagnostics = [path = options.profile / (std::to_string(GetCurrentProcessId()) + ".log")](std::string_view snapshot) {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream << snapshot;
        return stream.flush().good();
    };
    configTests(options.profile);
    sessionFlagTests();
    pairingSnapshotTests(options.profile);
    HANDLE raw = nullptr;
    check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw), "process token");
    Handle token(raw);
    alignas(TOKEN_USER) unsigned char data[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    DWORD size;
    check(GetTokenInformation(raw, TokenUser, data, sizeof(data), &size), "query SID");
    LPWSTR sid = nullptr;
    check(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data)->User.Sid, &sid), "format SID");
    options.ownerSid = sid;
    LocalFree(sid);
    check(ProcessIdToSessionId(GetCurrentProcessId(), &options.serviceSession), "session id");
    if (argc > 2) ++options.serviceSession;
    options.userOwnedTestPipe = true;
    options.testShare = options.profile / L"Downloads" / L"AuroraShare";
    std::filesystem::create_directory(options.testShare.parent_path());
    options.port = 0;
    options.pipeName += L".Test." + std::to_wstring(GetCurrentProcessId());
    const auto state = options.profile / L"sunshine_state.json";
    std::atomic<bool> grant{true};
    std::atomic<AuroraHostServiceDesktop> desktop{AuroraHostServiceDesktop::Ordinary};
    std::atomic<int> sessionLocked{0};
    options.consoleLockFlag = [&](unsigned long) -> std::optional<bool> {
        const int value = sessionLocked.load();
        if (value < 0) return std::nullopt;
        return value == 1;
    };
    std::atomic<AuroraHostLockFocus> lockFocus{AuroraHostLockFocus{}};
    options.desktopState = [&] { return desktop.load(); };
    options.lockFocus = [&] { return lockFocus.load(); };
    options.clients.stillPaired = [state](auto pem) { return pairedInState(state, pem); };
    options.clients.authorizeNewConnection = [&](auto pem) { return grant && pairedInState(state, pem); };
    Server server(std::move(options));
    check(server.start(), "companion start");
    std::cout << server.port() << std::endl;
    std::string line;
    while (std::getline(std::cin, line) && line != "stop") {
        if (line == "expire") { grant = false; server.notifyGrantsExpired(); }
        else if (line == "grant") grant = true;
        else if (line == "age") grant = false;
        else if (line == "ordinary") { desktop = AuroraHostServiceDesktop::Ordinary; sessionLocked = 0; }
        else if (line == "locked") { desktop = AuroraHostServiceDesktop::Locked; sessionLocked = 1; }
        else if (line == "session-locked" || line == "console-locked") sessionLocked = 1;
        else if (line == "session-unlocked" || line == "console-unlocked") sessionLocked = 0;
        else if (line == "session-unknown") sessionLocked = -1;
        else if (line == "denied") desktop = AuroraHostServiceDesktop::Denied;
        else if (line == "focus-unsupported") lockFocus = AuroraHostLockFocus{};
        else if (line == "focus-curtain") lockFocus = AuroraHostLockFocus{true, false};
        else if (line == "focus-password") lockFocus = AuroraHostLockFocus{true, true};
        else return 2;
        std::cout << "ok" << std::endl;
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << std::endl;
    return 1;
}
