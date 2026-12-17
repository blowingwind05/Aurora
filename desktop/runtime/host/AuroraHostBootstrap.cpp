// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraHostEntry.h"

#include <openssl/crypto.h>

#include <cstdio>

#ifdef _WIN32
#include "AuroraHostServiceSecurity.h"
#include "AuroraHostCompanion.h"
#include <uiautomationclient.h>
#include <wrl/client.h>
#include <algorithm>
#include <mutex>
#include <set>
#include <thread>
#include <openssl/rand.h>
#include <filesystem>
#else
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
#ifdef _WIN32
std::filesystem::path serviceTokenFile;
Aurora::HostService::Handle serviceCompanionReady;
#endif
}

AuroraHostBootstrap::~AuroraHostBootstrap()
{
    clearPassword();
#ifdef _WIN32
    if (stopEvent_) {
        if (serviceCompanionReady) {
            ResetEvent(serviceCompanionReady.get());
            serviceCompanionReady.reset();
        }
        Aurora::Companion::stopService();
        CloseHandle(stopEvent_);
    }
    if (readyEvent_) {
        CloseHandle(readyEvent_);
    }
    if (!serviceTokenFile.empty()) {
        DeleteFileW(serviceTokenFile.c_str());
        serviceTokenFile.clear();
    }
#endif
}

bool AuroraHostBootstrap::initialize(bool serviceWorker)
{
#ifdef _WIN32
    if (serviceWorker)
        return initializeService();
    // The desktop launcher supplies user-owned configuration.
    const auto system = Aurora::HostService::ownTokenSystemStatus();
    if (!system || *system)
        return false;
#else
    if (serviceWorker)
        return false;
#endif
    // Populate the engine's profile cache before consuming the launch environment.
    if (!auroraHostProfileReady()) {
        return false;
    }

#ifdef _WIN32
    wchar_t stopName[128];
    const auto length = GetEnvironmentVariableW(L"AURORA_SUNSHINE_STOP_EVENT", stopName, _countof(stopName));
    if (length == 0 || length >= _countof(stopName)) {
        return false;
    }
    stopEvent_ = OpenEventW(SYNCHRONIZE, FALSE, stopName);
    if (!stopEvent_) {
        return false;
    }
    SetEnvironmentVariableW(L"AURORA_SUNSHINE_PROFILE", nullptr);
    SetEnvironmentVariableW(L"AURORA_SUNSHINE_STOP_EVENT", nullptr);

    const auto input = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(input) != FILE_TYPE_PIPE) {
        std::fputs("Aurora requires an administration password pipe.\n", stderr);
        return false;
    }
#else
    struct stat inputInfo {};
    if (fstat(STDIN_FILENO, &inputInfo) != 0 || !S_ISFIFO(inputInfo.st_mode)) {
        return false;
    }
    unsetenv("AURORA_SUNSHINE_PROFILE");
    // The pipe belongs to Aurora and must not be inherited by launched applications.
    if (fcntl(STDIN_FILENO, F_SETFD, FD_CLOEXEC) == -1) {
        return false;
    }
#endif

    password_.resize(64);
    std::size_t offset = 0;
    while (offset < password_.size()) {
        auto* next = password_.data() + offset;
        const auto remaining = password_.size() - offset;
#ifdef _WIN32
        DWORD received = 0;
        if (!ReadFile(input, next, static_cast<DWORD>(remaining), &received, nullptr)) {
            break;
        }
#else
        const auto received = read(STDIN_FILENO, next, remaining);
        if (received < 0 && errno == EINTR) {
            continue;
        }
#endif
        if (received <= 0) {
            break;
        }
        offset += static_cast<std::size_t>(received);
    }
    if (offset != password_.size() || password_.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
        std::fputs("Aurora requires a 64-digit hexadecimal administration password.\n", stderr);
        clearPassword();
        return false;
    }
    return true;
}

bool AuroraHostBootstrap::waitForStop() const
{
#ifdef _WIN32
    return WaitForSingleObject(stopEvent_, 200) != WAIT_TIMEOUT;
#else
    // A crash can leave the parent's pipe inherited elsewhere. The managed host must still exit.
    if (getppid() == 1)
        return true;
    // Darwin reports a closed pipe as readable. No input is expected after the password.
    pollfd descriptor {STDIN_FILENO, POLLIN, 0};
    const auto ready = poll(&descriptor, 1, 200);
    return (ready > 0 && (descriptor.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) ||
           (ready < 0 && errno != EINTR);
#endif
}

void AuroraHostBootstrap::clearPassword()
{
    if (!password_.empty()) {
        OPENSSL_cleanse(password_.data(), password_.size());
        password_.clear();
    }
}

namespace {
#ifdef _WIN32
bool serviceHost = false;
DWORD serviceSession = MAXDWORD;
std::wstring serviceOwnerSid;
HANDLE serviceReady = nullptr;
HANDLE serviceStop = nullptr;

bool fixedProfileFile(const std::filesystem::path& path, std::string_view content)
{
    using namespace Aurora::HostService;
    const std::wstring_view noAdditionalReader;
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        Handle created(file);
        DWORD written = 0;
        if (!WriteFile(created.get(), content.data(), static_cast<DWORD>(content.size()), &written, nullptr) ||
            written != content.size())
            return false;
        created.reset();
        return protectedPath(path, false, &noAdditionalReader);
    }
    if (GetLastError() != ERROR_FILE_EXISTS || !protectedPath(path, false, &noAdditionalReader))
        return false;
    std::ifstream existing(path, std::ios::binary);
    std::string bytes(content.size() + 1, '\0');
    existing.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return existing.eof() && static_cast<std::size_t>(existing.gcount()) == content.size() &&
        std::string_view(bytes.data(), content.size()) == content;
}

bool publishControlFile(const std::filesystem::path& published, std::wstring_view owner,
                        std::string_view content)
{
    using namespace Aurora::HostService;
    auto temporary = published;
    temporary += L".new";
    for (const auto& path : {published, temporary}) {
        if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES &&
            !protectedPath(path, false, &owner))
            return false;
    }
    if (GetFileAttributesW(temporary.c_str()) != INVALID_FILE_ATTRIBUTES && !DeleteFileW(temporary.c_str()))
        return false;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (owner.empty() && !ConvertStringSecurityDescriptorToSecurityDescriptorW(
            PrivateConfigAcl, SDDL_REVISION_1, &descriptor, nullptr))
        return false;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    const auto raw = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, descriptor ? &attributes : nullptr, CREATE_NEW,
                                 FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (descriptor) LocalFree(descriptor);
    if (raw == INVALID_HANDLE_VALUE)
        return false;
    Handle file(raw);
    DWORD written = 0;
    const auto saved = WriteFile(file.get(), content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
        written == content.size() && FlushFileBuffers(file.get());
    file.reset();
    if (!saved || !protectedPath(temporary, false, &owner) ||
        !MoveFileExW(temporary.c_str(), published.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return protectedPath(published, false, &owner);
}

bool optionalIdentityFile(const std::filesystem::path& path, std::wstring_view reader, bool& present)
{
    present = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    return present ? Aurora::HostService::protectedPath(path, false, &reader)
                   : GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool publishServiceCertificate()
{
    using namespace Aurora::HostService;
    const auto name = L"cacert.pem";
    const auto source = profileDirectory() / L"credentials" / name;
    const std::wstring_view noAdditionalReader;
    const auto owner = readOwnerSid();
    if (owner.empty() || !protectedPath(source, false, &noAdditionalReader))
        return false;

    const std::wstring_view approvedReader(owner);
    const auto destination = controlDirectory() / L"credentials";
    if (!protectedPath(destination, true, &approvedReader))
        return false;
    std::ifstream certificate(source, std::ios::binary);
    std::array<char, 32 * 1024> bytes{};
    certificate.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!certificate.eof() || certificate.gcount() <= 0)
        return false;
    return publishControlFile(destination / name, approvedReader,
                              {bytes.data(), static_cast<std::size_t>(certificate.gcount())});
}

// The elevated engine only sees this fixed application list.
constexpr std::string_view ServiceApps = R"({"env":{},"apps":[{"name":"Desktop","image-path":"desktop.png"}]})";
constexpr std::string_view PinnedConfig =
    "port = 48989\n"
    "origin_web_ui_allowed = pc\n"
    "lan_encryption_mode = 2\n"
    "wan_encryption_mode = 2\n"
    "upnp = disabled\n"
    "system_tray = disabled\n"
    "cert = credentials/cacert.pem\n"
    "pkey = credentials/cakey.pem\n"
    "file_state = sunshine_state.json\n"
    "credentials_file = account.json\n"
    "file_apps = apps.json\n"
    "log_path = sunshine.log\n";
const std::string ServiceConfig = std::string(PinnedConfig) + "capture = ddx\nmin_log_level = info\n";
constexpr size_t ConfigLimit = 1024 * 1024;

bool prepareServiceConfig(const std::filesystem::path& profile)
{
    const auto file = profile / L"sunshine.conf";
    const std::wstring_view noAdditionalReader;
    bool present = false;
    if (!optionalIdentityFile(file, noAdditionalReader, present))
        return false;
    if (!present)
        return publishControlFile(file, noAdditionalReader, ServiceConfig);
    std::ifstream stream(file, std::ios::binary);
    std::string input(ConfigLimit + 1, '\0');
    stream.read(input.data(), static_cast<std::streamsize>(input.size()));
    if (!stream.eof() || stream.bad())
        return false;
    input.resize(static_cast<size_t>(stream.gcount()));
    stream.close();
    const auto sanitized = sanitizeServiceSunshineConfig(input);
    return sanitized.size() <= ConfigLimit && (sanitized == input || publishControlFile(file, noAdditionalReader, sanitized));
}

bool isLogonUiProcess(int pid)
{
    if (pid <= 0)
        return false;
    const Aurora::HostService::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,
                                                          FALSE, static_cast<DWORD>(pid)));
    wchar_t image[MAX_PATH];
    DWORD length = _countof(image);
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, image, &length))
        return false;
    std::wstring_view name(image, length);
    const auto separator = name.find_last_of(L"\\/");
    if (separator != name.npos)
        name.remove_prefix(separator + 1);
    return Aurora::HostService::equal(name, L"LogonUI.exe");
}

AuroraHostLockFocus readWinlogonFocus()
{
    struct ComApartment {
        const HRESULT result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
    };
    const ComApartment apartment;
    if (FAILED(apartment.result))
        return {};

    Microsoft::WRL::ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(uia.GetAddressOf()))))
        return {};

    AuroraHostLockFocus result{true, false};
    Microsoft::WRL::ComPtr<IUIAutomationElement> focused;
    if (SUCCEEDED(uia->GetFocusedElement(focused.GetAddressOf())) && focused) {
        CONTROLTYPEID controlType = 0;
        BOOL isPassword = FALSE;
        BOOL isEnabled = FALSE;
        int processId = 0;
        result.passwordFocused =
            SUCCEEDED(focused->get_CurrentControlType(&controlType)) && controlType == UIA_EditControlTypeId &&
            SUCCEEDED(focused->get_CurrentIsPassword(&isPassword)) && isPassword &&
            SUCCEEDED(focused->get_CurrentIsEnabled(&isEnabled)) && isEnabled &&
            SUCCEEDED(focused->get_CurrentProcessId(&processId)) && isLogonUiProcess(processId);
    }
    return result;
}
#endif
}

bool auroraHostServiceMode()
{
#ifdef _WIN32
    return serviceHost;
#else
    return false;
#endif
}

AuroraHostServiceDesktop auroraHostServiceDesktop()
{
    using Desktop = AuroraHostServiceDesktop;
#ifdef _WIN32
    using namespace Aurora::HostService;
    if (!serviceHost || serviceSession != WTSGetActiveConsoleSessionId() ||
        WaitForSingleObject(serviceStop, 0) != WAIT_TIMEOUT)
        return Desktop::Denied;
    const auto input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input)
        return Desktop::Denied;
    wchar_t name[128]{};
    const bool read = GetUserObjectInformationW(input, UOI_NAME, name, sizeof(name), nullptr) != FALSE;
    CloseDesktop(input);
    if (!read)
        return Desktop::Denied;
    if (equal(name, L"Default"))
        return Desktop::Ordinary;
    if (!equal(name, L"Winlogon"))
        return Desktop::Denied;

    // Winlogon also protects certain system prompts. Permit only an actual locked console.
    LPWSTR buffer = nullptr;
    DWORD bytes = 0;
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, serviceSession,
                                     WTSSessionInfoEx, &buffer, &bytes))
        return Desktop::Denied;
    const auto* information = reinterpret_cast<const WTSINFOEXW*>(buffer);
    const bool locked = information && bytes >= sizeof(WTSINFOEXW) && information->Level == 1 &&
        information->Data.WTSInfoExLevel1.SessionFlags == WTS_SESSIONSTATE_LOCK;
    WTSFreeMemory(buffer);
    return locked ? Desktop::Locked : Desktop::Denied;
#else
    return Desktop::Denied;
#endif
}

AuroraHostLockFocus auroraHostServiceLockFocus()
{
    AuroraHostLockFocus result;
#ifdef _WIN32
    if (auroraHostServiceDesktop() != AuroraHostServiceDesktop::Locked)
        return {};

    HDESK input = nullptr;
    try {
        std::thread worker([&] {
            input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_SWITCHDESKTOP);
            if (!input)
                input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
            if (!input)
                return;

            wchar_t name[128]{};
            if (!GetUserObjectInformationW(input, UOI_NAME, name, sizeof(name), nullptr) ||
                !Aurora::HostService::equal(name, L"Winlogon") || !SetThreadDesktop(input))
                return;

            result = readWinlogonFocus();
        });
        worker.join();
    } catch (const std::system_error&) {
        return {};
    }
    // A desktop handle cannot be closed while the worker thread is attached to it.
    if (input)
        CloseDesktop(input);
#endif
    return result;
}

bool auroraHostServiceDesktopAllowed()
{
    return !auroraHostServiceMode() || auroraHostServiceDesktop() != AuroraHostServiceDesktop::Denied;
}

#ifdef _WIN32
std::wstring auroraHostServiceOwnerSid()
{
    return serviceHost ? serviceOwnerSid : std::wstring{};
}

std::string sanitizeServiceSunshineConfig(std::string_view input)
{
    static const std::set<std::string_view> tunables = {
        "encoder", "adapter_name", "output_name", "fps", "capture", "audio_sink", "virtual_sink",
        "stream_audio", "hevc_mode", "av1_mode", "qp", "min_threads", "min_log_level", "sw_preset",
        "sw_tune", "max_bitrate", "minimum_fps_target", "key_rightalt_to_key_win", "nvenc_preset",
        "nvenc_vbv_increase", "nvenc_spatial_aq", "nvenc_twopass", "nvenc_h264_cavlc",
        "nvenc_split_encode", "nvenc_realtime_hags", "nvenc_opengl_vulkan_on_dxgi",
        "nvenc_latency_over_power", "amd_quality", "amd_rc", "amd_coder", "amd_usage",
        "amd_preanalysis", "amd_vbaq", "amd_enforce_hrd", "amd_max_au_size", "qsv_preset",
        "qsv_coder", "qsv_slow_hevc", "dd_configuration_option", "dd_resolution_option",
        "dd_manual_resolution", "dd_refresh_rate_option", "dd_manual_refresh_rate", "dd_hdr_option",
        "dd_config_revert_on_disconnect", "dd_config_revert_delay", "dd_wa_hdr_toggle_delay",
        "dd_mode_remapping", "sunshine_name", "gamepad", "gamepad_driver", "controller", "keyboard",
        "mouse", "native_pen_touch", "high_resolution_scrolling", "always_send_scancodes", "key_repeat_delay",
        "key_repeat_frequency", "back_button_timeout", "ds4_back_as_touchpad_click", "motion_as_ds4",
        "touchpad_as_ds4", "virtualhid_randomize_mac", "fec_percentage", "packetsize",
    };
    const auto trim = [](std::string_view s) {
        const auto first = s.find_first_not_of(" \t");
        return first == s.npos ? std::string_view{} : s.substr(first, s.find_last_not_of(" \t") - first + 1);
    };
    std::string result(PinnedConfig);
    std::set<std::string_view> written;
    while (!input.empty()) {
        const auto end = input.find('\n');
        auto line = input.substr(0, end);
        input.remove_prefix(end == input.npos ? input.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = line.substr(0, line.find('#'));
        const auto eq = line.find('=');
        if (eq == line.npos) continue;
        const auto key = trim(line.substr(0, eq));
        const auto value = trim(line.substr(eq + 1));
        // Emit only scalar options. Sunshine's '[' syntax can consume subsequent lines.
        if (!tunables.count(key) || value.empty() || value.front() == '[' ||
            std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
            !written.insert(key).second) continue;
        result.append(key).append(" = ").append(value).append("\n");
    }
    return result;
}

bool auroraHostSaveServiceConfig(std::string_view input)
{
    static std::mutex writes;
    std::lock_guard lock(writes);
    const std::wstring_view noAdditionalReader;
    const auto profile = Aurora::HostService::profileDirectory();
    if (!serviceHost || input.size() > ConfigLimit || profile.empty() ||
        !Aurora::HostService::protectedPath(profile, true, &noAdditionalReader))
        return false;
    const auto sanitized = sanitizeServiceSunshineConfig(input);
    return sanitized.size() <= ConfigLimit && publishControlFile(profile / L"sunshine.conf", noAdditionalReader, sanitized);
}
#endif

void auroraHostServiceReady(AuroraHostAuthorize authorize)
{
#ifdef _WIN32
    if (!serviceHost || !serviceReady || WaitForSingleObject(serviceStop, 0) != WAIT_TIMEOUT)
        return;
    if (!publishServiceCertificate()) {
        std::fputs("Aurora could not publish the service host certificate.\n", stderr);
        SetEvent(serviceStop);
        return;
    }
    Aurora::Companion::Options options;
    options.profile = Aurora::HostService::profileDirectory();
    options.ownerSid = Aurora::HostService::readOwnerSid();
    options.serviceSession = serviceSession;
    options.consoleLockFlag = Aurora::HostService::readConsoleLockFlag;
    options.publishDiagnostics = [owner = options.ownerSid](std::string_view snapshot) {
        const auto folder = Aurora::HostService::controlDirectory();
        const std::wstring_view reader(owner);
        return !owner.empty() && !folder.empty() && Aurora::HostService::protectedPath(folder, true, &reader) &&
            publishControlFile(folder / L"companion-requests.log", reader, snapshot);
    };
    options.clients.authorizeNewConnection = authorize;
    options.clients.stillPaired = [file = options.profile / L"sunshine_state.json"](std::string_view pem) {
        return Aurora::Companion::pairedInState(file, pem);
    };
    const std::wstring_view noAdditionalReader;
    if (!Aurora::HostService::sessionOwnedBy(serviceSession, options.ownerSid) ||
        !Aurora::HostService::protectedPath(options.profile / L"credentials" / L"cakey.pem", false, &noAdditionalReader) ||
        !Aurora::Companion::startService(std::move(options))) {
        std::fputs("Aurora could not start the service companion.\n", stderr);
        SetEvent(serviceStop);
        return;
    }
    if (!SetEvent(serviceCompanionReady.get()) || !SetEvent(serviceReady))
        SetEvent(serviceStop);
#else
    (void)authorize;
#endif
}

#ifdef _WIN32
bool AuroraHostBootstrap::initializeService()
{
    using namespace Aurora::HostService;
    DWORD session = MAXDWORD;
    const auto profile = profileDirectory();
    const auto control = controlDirectory();
    const auto owner = readOwnerSid();
    const std::wstring_view approvedReader(owner);
    const std::wstring_view noAdditionalReader;
    bool certPresent = false;
    bool keyPresent = false;
    bool statePresent = false;
    bool publicCertPresent = false;
    if (profile.empty() || control.empty() || !ownTokenIsSystem() || !installedImage(L"AuroraHost.exe") ||
        !ProcessIdToSessionId(GetCurrentProcessId(), &session) || !sessionOwnedBy(session, owner) ||
        !protectedPath(profile, true, &noAdditionalReader) ||
        !protectedPath(profile / L"credentials", true, &noAdditionalReader) ||
        !optionalIdentityFile(profile / L"credentials" / L"cacert.pem", noAdditionalReader, certPresent) ||
        !optionalIdentityFile(profile / L"credentials" / L"cakey.pem", noAdditionalReader, keyPresent) ||
        certPresent != keyPresent ||
        !optionalIdentityFile(profile / L"sunshine_state.json", noAdditionalReader, statePresent) ||
        (statePresent && !certPresent) ||
        !protectedPath(control, true, &approvedReader) ||
        !protectedPath(control / L"credentials", true, &approvedReader) ||
        !optionalIdentityFile(control / L"credentials" / L"cacert.pem", approvedReader, publicCertPresent) ||
        !prepareServiceConfig(profile) ||
        !fixedProfileFile(profile / L"apps.json", ServiceApps))
        return false;

    Handle stop(OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE | READ_CONTROL, FALSE, StopEvent));
    Handle ready(OpenEventW(EVENT_MODIFY_STATE | READ_CONTROL, FALSE, ReadyEvent));
    Handle companionReady(OpenEventW(EVENT_MODIFY_STATE | READ_CONTROL, FALSE, CompanionReadyEvent));
    constexpr DWORD eventWriteRights = GENERIC_ALL | GENERIC_WRITE | WRITE_DAC |
        WRITE_OWNER | DELETE | EVENT_MODIFY_STATE;
    if (!stop || !ready || !companionReady || !administratorOwned(companionReady.get(), SE_KERNEL_OBJECT, eventWriteRights) ||
        !administratorOwned(stop.get(), SE_KERNEL_OBJECT, eventWriteRights) ||
        !administratorOwned(ready.get(), SE_KERNEL_OBJECT, eventWriteRights))
        return false;
    // Sunshine initializes its profile cache before main. Accept only the fixed profile
    // passed in by the service at process creation.
    wchar_t inheritedProfile[MAX_PATH]{};
    const auto inheritedLength = GetEnvironmentVariableW(L"AURORA_SUNSHINE_PROFILE", inheritedProfile,
                                                         _countof(inheritedProfile));
    if (!inheritedLength || inheritedLength >= _countof(inheritedProfile) ||
        !equal(std::wstring_view(inheritedProfile, inheritedLength), profile.native()) ||
        !SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR) ||
        !auroraHostProfileReady())
        return false;
    SetEnvironmentVariableW(L"AURORA_SUNSHINE_PROFILE", nullptr);

    std::array<unsigned char, 32> random{};
    if (RAND_priv_bytes(random.data(), static_cast<int>(random.size())) != 1)
        return false;
    constexpr char digits[] = "0123456789ABCDEF";
    password_.resize(random.size() * 2);
    for (std::size_t index = 0; index < random.size(); ++index) {
        password_[index * 2] = digits[random[index] >> 4];
        password_[index * 2 + 1] = digits[random[index] & 15];
    }
    OPENSSL_cleanse(random.data(), random.size());
    const auto token = control / L"admin-token";
    if (!publishControlFile(token, approvedReader, password_))
        return false;
    serviceTokenFile = token;
    stopEvent_ = stop.release();
    serviceStop = stopEvent_;
    readyEvent_ = ready.release();
    serviceReady = readyEvent_;
    serviceCompanionReady = std::move(companionReady);
    serviceSession = session;
    serviceOwnerSid = owner;
    serviceHost = true;
    return true;
}
#endif
