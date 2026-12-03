// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <devpropdef.h>
#include <newdev.h>
#include <sddl.h>
#include <setupapi.h>
#include <shlobj.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr GUID displayClass {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
constexpr DEVPROPKEY addedByAurora {{0x4c2da38d, 0x72e1, 0x4efa, {0x9c, 0x36, 0x4c, 0x57, 0x16, 0x08, 0xc4, 0xba}}, 2};
constexpr wchar_t hardwareId[] = L"Root\\MttVDD\0";
constexpr wchar_t packageLedger[] = L"SOFTWARE\\Aurora\\VirtualDisplay";
constexpr std::array packageFiles {L"MttVDD.inf", L"MttVDD.cat", L"MttVDD.dll"};
constexpr std::array packageHashes {
    L"550D211FE481E74DFE3F9D724ED78BE48B3A9113405965D683D9373E8D672F5D",
    L"08A0093FC9B2E32B287A6F8A77CA4DE0A31830D29FC33D2B13A918DC859468F6",
    L"C9CA837F57A98FBD43BC416A7F535A95843626E7759EAF85CF0CD7CE334DBB05"
};

struct DeviceSet {
    HDEVINFO handle;
    ~DeviceSet() { if (handle != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(handle); }
};

struct RegistryKey {
    HKEY handle = nullptr;
    ~RegistryKey() { if (handle) RegCloseKey(handle); }
};

std::vector<BYTE> readPackageFile(const std::filesystem::path &file)
{
    std::ifstream input(file, std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > 1024 * 1024) return {};
    std::vector<BYTE> bytes(static_cast<std::size_t>(size));
    input.seekg(0);
    if (!input.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return {};
    return bytes;
}

bool matchesHash(const std::vector<BYTE> &bytes, std::wstring_view expected)
{
    std::array<BYTE, 32> hash {};
    DWORD hashSize = static_cast<DWORD>(hash.size());
    if (bytes.empty() || !CryptHashCertificate2(BCRYPT_SHA256_ALGORITHM, 0, nullptr, bytes.data(),
            static_cast<DWORD>(bytes.size()), hash.data(), &hashSize) || hashSize != hash.size()) return false;
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::array<wchar_t, 64> actual {};
    for (std::size_t i = 0; i < hash.size(); ++i) {
        actual[2 * i] = hex[hash[i] >> 4];
        actual[2 * i + 1] = hex[hash[i] & 15];
    }
    return std::wstring_view(actual.data(), actual.size()) == expected;
}

class DriverStagingDirectory {
public:
    DWORD prepare(const std::filesystem::path &source)
    {
        // The portable folder can be user-writable. SetupAPI gets only verified
        // copies in a directory writable by administrators and SYSTEM.
        PWSTR programFiles = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &programFiles))) {
            CoTaskMemFree(programFiles);
            return ERROR_PATH_NOT_FOUND;
        }
        std::filesystem::path parent(programFiles);
        CoTaskMemFree(programFiles);

        GUID id {};
        wchar_t suffix[39] {};
        if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, 39)) return ERROR_GEN_FAILURE;
        auto path = parent / (std::wstring(L"Aurora VDD Setup ") + suffix);
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",
                SDDL_REVISION_1, &descriptor, nullptr)) return GetLastError();
        SECURITY_ATTRIBUTES attributes {sizeof(attributes), descriptor, FALSE};
        const bool created = CreateDirectoryW(path.c_str(), &attributes);
        const auto error = created ? ERROR_SUCCESS : GetLastError();
        LocalFree(descriptor);
        if (!created) return error;
        path_ = std::move(path);

        for (std::size_t i = 0; i < packageFiles.size(); ++i) {
            const auto contents = readPackageFile(source / packageFiles[i]);
            if (!matchesHash(contents, packageHashes[i])) return ERROR_INVALID_IMAGE_HASH;
            std::ofstream output(path_ / packageFiles[i], std::ios::binary);
            output.write(reinterpret_cast<const char *>(contents.data()),
                static_cast<std::streamsize>(contents.size()));
            output.close();
            if (!output) return ERROR_WRITE_FAULT;
        }
        return ERROR_SUCCESS;
    }

    std::filesystem::path inf() const { return path_ / packageFiles.front(); }

    ~DriverStagingDirectory()
    {
        if (path_.empty()) return;
        for (const auto name : packageFiles) DeleteFileW((path_ / name).c_str());
        RemoveDirectoryW(path_.c_str());
    }

private:
    std::filesystem::path path_;
};

bool isAuroraDevice(HDEVINFO list, SP_DEVINFO_DATA &entry)
{
    BYTE value = static_cast<BYTE>(DEVPROP_FALSE);
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    return SetupDiGetDevicePropertyW(list, &entry, &addedByAurora, &type, &value, sizeof(value), nullptr, 0) &&
           type == DEVPROP_TYPE_BOOLEAN && value == static_cast<BYTE>(DEVPROP_TRUE);
}

bool hasHardwareId(HDEVINFO list, SP_DEVINFO_DATA &entry)
{
    DWORD bytes = 0;
    SetupDiGetDeviceRegistryPropertyW(list, &entry, SPDRP_HARDWAREID, nullptr, nullptr, 0, &bytes);
    if (bytes == 0) return false;
    std::vector<wchar_t> ids(bytes / sizeof(wchar_t) + 2);
    DWORD type = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(list, &entry, SPDRP_HARDWAREID, &type,
            reinterpret_cast<BYTE *>(ids.data()), bytes, nullptr) || type != REG_MULTI_SZ) return false;
    for (auto id = ids.data(); *id; id += wcslen(id) + 1) {
        if (_wcsicmp(id, hardwareId) == 0) return true;
    }
    return false;
}

constexpr bool isPublishedInf(std::wstring_view name)
{
    return name.size() > 7 && name.starts_with(L"oem") && name.ends_with(L".inf") &&
        std::ranges::all_of(name.substr(3, name.size() - 7), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

static_assert(isPublishedInf(L"oem0.inf") && isPublishedInf(L"oem363.inf"));
static_assert(!isPublishedInf(L"oem.inf") && !isPublishedInf(L"display.inf") && !isPublishedInf(L"../oem0.inf"));

DWORD stagePackage(const std::filesystem::path &inf)
{
    RegistryKey ledger;
    const auto opened = RegCreateKeyExW(HKEY_LOCAL_MACHINE, packageLedger, 0, nullptr, 0,
        KEY_SET_VALUE, nullptr, &ledger.handle, nullptr);
    if (opened != ERROR_SUCCESS) return opened;

    wchar_t published[MAX_PATH] {};
    PWSTR name = nullptr;
    if (!SetupCopyOEMInfW(inf.c_str(), nullptr, SPOST_PATH, SP_COPY_NOOVERWRITE, published,
            MAX_PATH, nullptr, &name)) {
        const auto error = GetLastError();
        // A package already in the driver store belongs to its original installer.
        return error == ERROR_FILE_EXISTS ? ERROR_SUCCESS : error;
    }

    wchar_t stored[MAX_PATH] {};
    const auto result = name && isPublishedInf(name) &&
            SetupGetInfDriverStoreLocationW(published, nullptr, nullptr, stored, MAX_PATH, nullptr)
        ? RegSetValueExW(ledger.handle, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(stored),
            static_cast<DWORD>((wcslen(stored) + 1) * sizeof(wchar_t)))
        : ERROR_INVALID_DATA;
    if (result != ERROR_SUCCESS && name && isPublishedInf(name)) SetupUninstallOEMInfW(name, 0, nullptr);
    return result;
}

DWORD removeOwnedPackages(bool rebootPending)
{
    RegistryKey ledger;
    const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, packageLedger, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &ledger.handle);
    if (opened == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (opened != ERROR_SUCCESS) return opened;

    for (;;) {
        wchar_t name[MAX_PATH] {};
        wchar_t stored[MAX_PATH] {};
        DWORD nameSize = MAX_PATH;
        DWORD type = 0;
        DWORD bytes = sizeof(stored);
        const auto next = RegEnumValueW(ledger.handle, 0, name, &nameSize, nullptr, &type,
            reinterpret_cast<BYTE *>(stored), &bytes);
        if (next == ERROR_NO_MORE_ITEMS) break;
        if (next != ERROR_SUCCESS) return next;
        if (type != REG_SZ || bytes < sizeof(wchar_t) || bytes > sizeof(stored) || bytes % sizeof(wchar_t) ||
            stored[bytes / sizeof(wchar_t) - 1] != L'\0' || !isPublishedInf({name, nameSize})) return ERROR_INVALID_DATA;

        wchar_t windows[MAX_PATH] {};
        const auto length = GetWindowsDirectoryW(windows, MAX_PATH);
        if (!length || length >= MAX_PATH) return ERROR_BAD_PATHNAME;
        const auto published = std::filesystem::path(windows) / L"INF" / name;
        wchar_t current[MAX_PATH] {};
        if (SetupGetInfDriverStoreLocationW(published.c_str(), nullptr, nullptr, current, MAX_PATH, nullptr)) {
            // Check the store identity because Windows can reuse a published OEM INF number.
            if (_wcsicmp(stored, current) == 0 && !SetupUninstallOEMInfW(name, 0, nullptr)) {
                const auto error = GetLastError();
                if (error == ERROR_INF_IN_USE_BY_DEVICES) {
                    return rebootPending ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_BUSY;
                }
                if (error != ERROR_FILE_NOT_FOUND) return error;
            }
        } else if (const auto error = GetLastError(); error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            return error;
        }

        const auto deleted = RegDeleteValueW(ledger.handle, name);
        if (deleted != ERROR_SUCCESS) return deleted;
    }
    RegCloseKey(ledger.handle);
    ledger.handle = nullptr;
    return RegDeleteKeyW(HKEY_LOCAL_MACHINE, packageLedger);
}

struct DisplayPaths {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

DWORD readDisplayPaths(UINT32 flags, DisplayPaths &snapshot)
{
    for (int attempt = 0; ; ++attempt) {
        UINT32 pathCount = 0, modeCount = 0;
        auto result = GetDisplayConfigBufferSizes(flags, &pathCount, &modeCount);
        if (result != ERROR_SUCCESS) return result;
        snapshot.paths.resize(pathCount);
        snapshot.modes.resize(modeCount);
        if (pathCount == 0) return ERROR_SUCCESS;
        result = QueryDisplayConfig(flags, &pathCount, snapshot.paths.data(), &modeCount, snapshot.modes.data(), nullptr);
        if (result == ERROR_INSUFFICIENT_BUFFER && attempt < 2) continue;
        if (result != ERROR_SUCCESS) return result;
        snapshot.paths.resize(pathCount);
        snapshot.modes.resize(modeCount);
        return ERROR_SUCCESS;
    }
}

DWORD findMttOutputs(const DisplayPaths &snapshot, bool ownedOnly, bool &found)
{
    found = false;
    DeviceSet devices {SetupDiCreateDeviceInfoList(nullptr, nullptr)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    for (const auto &path : snapshot.paths) {
        const auto &target = path.targetInfo;
        if (!target.targetAvailable && !(path.flags & DISPLAYCONFIG_PATH_ACTIVE)) continue;
        DISPLAYCONFIG_ADAPTER_NAME name {{DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME, sizeof(name), target.adapterId, 0}};
        if (const auto result = DisplayConfigGetDeviceInfo(&name.header); result != ERROR_SUCCESS) return result;

        SP_DEVICE_INTERFACE_DATA entry {sizeof(entry)};
        if (!SetupDiOpenDeviceInterfaceW(devices.handle, name.adapterDevicePath, 0, &entry)) return GetLastError();
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(devices.handle, &entry, nullptr, 0, &bytes, nullptr);
        if (bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) return ERROR_INVALID_DATA;
        std::vector<BYTE> storage(bytes);
        auto *info = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(storage.data());
        info->cbSize = sizeof(*info);
        SP_DEVINFO_DATA device {sizeof(device)};
        if (!SetupDiGetDeviceInterfaceDetailW(devices.handle, &entry, info, bytes, nullptr, &device)) return GetLastError();
        if (hasHardwareId(devices.handle, device) && (!ownedOnly || isAuroraDevice(devices.handle, device))) {
            found = true;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_SUCCESS;
}

DWORD removeAdapter()
{
    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, L"ROOT", nullptr, 0)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    std::vector<SP_DEVINFO_DATA> owned;
    SP_DEVINFO_DATA entry {sizeof(entry)};
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        if (hasHardwareId(devices.handle, entry) && isAuroraDevice(devices.handle, entry)) owned.push_back(entry);
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) return GetLastError();
    if (!owned.empty()) {
        DisplayPaths active;
        if (const auto status = readDisplayPaths(QDC_ONLY_ACTIVE_PATHS, active); status != ERROR_SUCCESS) return status;
        bool inUse = false;
        if (const auto status = findMttOutputs(active, true, inUse); status != ERROR_SUCCESS) return status;
        if (inUse) return ERROR_BUSY;
    }

    bool needsRestart = false;
    for (auto &device : owned) {
        if (!SetupDiCallClassInstaller(DIF_REMOVE, devices.handle, &device)) return GetLastError();
        SP_DEVINSTALL_PARAMS_W params {sizeof(params)};
        if (SetupDiGetDeviceInstallParamsW(devices.handle, &device, &params)) {
            needsRestart |= (params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
        }
    }
    const auto result = removeOwnedPackages(needsRestart);
    return result == ERROR_SUCCESS && needsRestart ? ERROR_SUCCESS_REBOOT_REQUIRED : result;
}

DWORD installAdapter(const std::filesystem::path &folder, bool unattended)
{
    DisplayPaths available;
    if (const auto result = readDisplayPaths(QDC_ALL_PATHS, available); result != ERROR_SUCCESS) return result;
    bool ready = false;
    if (const auto result = findMttOutputs(available, false, ready); result != ERROR_SUCCESS) return result;
    if (ready) return ERROR_SUCCESS;

    DisplayPaths original;
    if (const auto result = readDisplayPaths(QDC_ONLY_ACTIVE_PATHS, original); result != ERROR_SUCCESS) return result;

    DriverStagingDirectory staging;
    if (const auto status = staging.prepare(folder); status != ERROR_SUCCESS) return status;
    const auto inf = staging.inf();

    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, L"ROOT", nullptr, DIGCF_PRESENT)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    SP_DEVINFO_DATA entry {sizeof(entry)};
    bool registered = false;
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        if (!hasHardwareId(devices.handle, entry)) continue;
        if (!isAuroraDevice(devices.handle, entry)) return ERROR_ALREADY_EXISTS;
        registered = true;
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) return GetLastError();
    DeviceSet created {registered ? INVALID_HANDLE_VALUE : SetupDiCreateDeviceInfoList(&displayClass, nullptr)};
    if (!registered) {
        if (created.handle == INVALID_HANDLE_VALUE) return GetLastError();
        entry = {sizeof(entry)};
        if (!SetupDiCreateDeviceInfoW(created.handle, L"Display", &displayClass, L"Aurora Virtual Display",
                nullptr, DICD_GENERATE_ID, &entry) ||
            !SetupDiSetDeviceRegistryPropertyW(created.handle, &entry, SPDRP_HARDWAREID,
                reinterpret_cast<const BYTE *>(hardwareId), sizeof(hardwareId)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, created.handle, &entry)) return GetLastError();
        BYTE owned = static_cast<BYTE>(DEVPROP_TRUE);
        if (!SetupDiSetDevicePropertyW(created.handle, &entry, &addedByAurora, DEVPROP_TYPE_BOOLEAN, &owned, sizeof(owned), 0)) {
            const auto result = GetLastError();
            if (!SetupDiCallClassInstaller(DIF_REMOVE, created.handle, &entry)) return GetLastError();
            return result;
        }
    }
    const auto undoInstall = [&](DWORD error) {
        if (registered) return error;
        if (!SetupDiCallClassInstaller(DIF_REMOVE, created.handle, &entry)) return GetLastError();
        const auto cleanup = removeOwnedPackages(false);
        return cleanup == ERROR_SUCCESS ? error : cleanup;
    };
    if (const auto staged = stagePackage(inf); staged != ERROR_SUCCESS) return undoInstall(staged);

    BOOL needsRestart = FALSE;
    const bool updated = UpdateDriverForPlugAndPlayDevicesW(nullptr, hardwareId, inf.c_str(),
        unattended ? INSTALLFLAG_NONINTERACTIVE : 0, &needsRestart);
    const DWORD updateError = updated ? ERROR_SUCCESS : GetLastError();
    DWORD result = updated ? ERROR_NOT_READY : updateError;
    for (int attempt = 0; attempt < 40; ++attempt) {
        if (readDisplayPaths(QDC_ALL_PATHS, available) == ERROR_SUCCESS &&
            findMttOutputs(available, true, ready) == ERROR_SUCCESS && ready) {
            DisplayPaths active;
            bool extended = false;
            result = readDisplayPaths(QDC_ONLY_ACTIVE_PATHS, active);
            if (result == ERROR_SUCCESS) result = findMttOutputs(active, true, extended);
            if (result == ERROR_SUCCESS && extended && !original.paths.empty()) {
                result = SetDisplayConfig(static_cast<UINT32>(original.paths.size()), original.paths.data(),
                    static_cast<UINT32>(original.modes.size()), original.modes.data(),
                    SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE);
                if (result == ERROR_SUCCESS) result = readDisplayPaths(QDC_ONLY_ACTIVE_PATHS, active);
                if (result == ERROR_SUCCESS) result = findMttOutputs(active, true, extended);
                if (result == ERROR_SUCCESS && extended) result = ERROR_NOT_READY;
            }
            break;
        }
        if (needsRestart) break;
        Sleep(100);
    }
    if (needsRestart && !ready) return ERROR_SUCCESS_REBOOT_REQUIRED;
    if (result == ERROR_SUCCESS) return ERROR_SUCCESS;
    return undoInstall(result);
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    std::wstring executable(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!size || size >= executable.size()) return ERROR_BAD_PATHNAME;
    executable.resize(size);
    const auto executablePath = std::filesystem::path(executable);
    const std::wstring_view command {arguments};
    const bool unattended = command == L"/setup-silent";
    const bool quiet = unattended || command == L"/setup";
    const bool removing = !quiet && _wcsicmp(executablePath.filename().c_str(), L"Remove Virtual Display.exe") == 0;
    if (!quiet && !command.empty()) return ERROR_INVALID_PARAMETER;
    const auto folder = quiet ? executablePath.parent_path()
        : executablePath.parent_path() / L"Components" / L"VirtualDisplay";

    // The installed and portable launchers share the same machine-wide registration.
    const HANDLE lock = CreateMutexW(nullptr, FALSE, L"Global\\AuroraVirtualDisplayInstall");
    if (!lock) return static_cast<int>(GetLastError());
    const DWORD wait = WaitForSingleObject(lock, 30000);
    DWORD result = ERROR_BUSY;
    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
        if (unattended) SetupSetNonInteractiveMode(TRUE);
        result = removing ? removeAdapter() : installAdapter(folder, unattended);
        ReleaseMutex(lock);
    }
    CloseHandle(lock);

    if (!quiet) {
        const bool succeeded = result == ERROR_SUCCESS || result == ERROR_SUCCESS_REBOOT_REQUIRED;
        std::wstring message;
        if (removing && result == ERROR_BUSY) message = L"虚拟屏仍在使用。请先退出关屏模式并结束远控，再移除驱动。";
        else if (result == ERROR_SUCCESS_REBOOT_REQUIRED) message = removing
            ? L"请重启 Windows，然后再次运行移除程序以完成清理。"
            : L"驱动已安装，请重启 Windows。";
        else if (result == ERROR_SUCCESS) message = removing ? L"Aurora 的虚拟显示驱动清理已完成。" : L"虚拟显示器驱动已就绪。";
        else message = (removing ? L"无法移除虚拟显示器驱动。Windows 错误 " :
            L"无法安装虚拟显示器驱动。Windows 错误 ") + std::to_wstring(result) + L"。";
        MessageBoxW(nullptr, message.c_str(), L"Aurora 虚拟显示器", MB_OK | (succeeded ? MB_ICONINFORMATION : MB_ICONERROR));
    }
    return static_cast<int>(result);
}
