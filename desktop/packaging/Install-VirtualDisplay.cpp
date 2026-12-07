// SPDX-License-Identifier: GPL-3.0-only
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <bcrypt.h>
#include <devpropdef.h>
#include <newdev.h>
#include <sddl.h>
#include <setupapi.h>
#include <shlobj.h>
#include <wincrypt.h>

#include "VirtualDisplayLogic.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {
using namespace aurora::virtual_display;
constexpr GUID displayClass {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
constexpr DEVPROPKEY addedByAurora {{0x4c2da38d, 0x72e1, 0x4efa, {0x9c, 0x36, 0x4c, 0x57, 0x16, 0x08, 0xc4, 0xba}}, 2};
constexpr wchar_t hardwareId[] = L"Root\\MttVDD\0";
constexpr wchar_t packageLedger[] = L"SOFTWARE\\Aurora\\VirtualDisplay";
constexpr wchar_t vendorSettings[] = L"SOFTWARE\\MikeTheTech\\VirtualDisplayDriver";
constexpr wchar_t settingsDrive[] = L"C:\\";
constexpr wchar_t settingsDirectory[] = L"C:\\VirtualDisplayDriver";
constexpr wchar_t optionsFile[] = L"option.txt";

// MttVDD 26.12.3 reads the count on the first line. The remaining modes
// retain its built-in fallback, including the 1280x720 130 Hz mode.
constexpr std::string_view defaultOptions =
    "5\n# Aurora Virtual Display defaults v1\n"
    "800,600,30\n800,600,60\n800,600,90\n800,600,120\n800,600,144\n800,600,165\n"
    "1280,720,30\n1280,720,60\n1280,720,90\n1280,720,130\n1280,720,144\n1280,720,165\n"
    "1366,768,30\n1366,768,60\n1366,768,90\n1366,768,120\n1366,768,144\n1366,768,165\n"
    "1920,1080,30\n1920,1080,60\n1920,1080,90\n1920,1080,120\n1920,1080,144\n1920,1080,165\n"
    "2560,1440,30\n2560,1440,60\n2560,1440,90\n2560,1440,120\n2560,1440,144\n2560,1440,165\n"
    "3840,2160,30\n3840,2160,60\n3840,2160,90\n3840,2160,120\n3840,2160,144\n3840,2160,165\n";
constexpr wchar_t settingsDirectoryAcl[] = L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;GRGX;;;LS)";
constexpr wchar_t settingsFileAcl[] = L"O:BAG:BAD:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;GRGX;;;LS)";
constexpr std::array packageFiles {L"MttVDD.inf", L"MttVDD.cat", L"MttVDD.dll"};
constexpr std::array packageHashes {
    L"2CB2BBF71A3174BC37E5E12BE245EB8B767B6B3AAC0AB2B36DA55CCC61F943B9",
    L"EE3501E3120210E16CF198B57CAC55B23F4AD41A58F597199D99C47D6A5F5AC8",
    L"B0E39E6EA01171F1DCA7B047D09100400F40883CE6A4FE1B37EB80AC095D7828"
};

struct DeviceSet {
    HDEVINFO handle;
    ~DeviceSet() { if (handle != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(handle); }
};

struct RegistryKey {
    HKEY handle = nullptr;
    ~RegistryKey() { if (handle) RegCloseKey(handle); }
};

struct SecurityDescriptor {
    PSECURITY_DESCRIPTOR value = nullptr;
    ~SecurityDescriptor() { if (value) LocalFree(value); }
};

struct FileHandle {
    HANDLE value = INVALID_HANDLE_VALUE;
    ~FileHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

static_assert(defaultOptions.front() == '0' + defaultOutputCount && defaultOptions[1] == '\n');

bool trustedPathAcl(HANDLE file, bool parent)
{
    SecurityDescriptor descriptor;
    PSID owner = nullptr;
    PACL acl = nullptr;
    if (GetSecurityInfo(file, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &owner, nullptr, &acl, nullptr, &descriptor.value) != ERROR_SUCCESS || !owner || !acl) return false;

    PSID installer = nullptr;
    if (parent && !ConvertStringSidToSidW(
            L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464", &installer)) return false;
    SecurityDescriptor installerSid {installer};
    const auto trusted = [&](PSID sid) {
        return IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinBuiltinAdministratorsSid) ||
            (installer && EqualSid(sid, installer));
    };
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (!trusted(owner) || (!parent && (!GetSecurityDescriptorControl(descriptor.value, &control, &revision) ||
            !(control & SE_DACL_PROTECTED)))) return false;

    constexpr DWORD parentMutation = FILE_DELETE_CHILD | DELETE | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
    constexpr DWORD readOnly = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE | GENERIC_READ | GENERIC_EXECUTE;
    for (DWORD index = 0; index < acl->AceCount; ++index) {
        void *entry = nullptr;
        if (!GetAce(acl, index, &entry)) return false;
        const auto *header = static_cast<ACE_HEADER *>(entry);
        if (header->AceType == ACCESS_DENIED_ACE_TYPE || (parent && (header->AceFlags & INHERIT_ONLY_ACE))) continue;
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) return false;
        auto *allow = static_cast<ACCESS_ALLOWED_ACE *>(entry);
        if (trusted(&allow->SidStart)) continue;
        if (parent ? (allow->Mask & parentMutation) != 0
                   : !IsWellKnownSid(&allow->SidStart, WinLocalServiceSid) || (allow->Mask & ~readOnly) != 0) return false;
    }
    return true;
}

bool plainSettingsPath(HANDLE file, bool directory, bool parent = false)
{
    BY_HANDLE_FILE_INFORMATION info {};
    return file != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory &&
        (directory || info.nNumberOfLinks == 1) && trustedPathAcl(file, parent);
}

bool safeSettingsDrive()
{
    if (GetDriveTypeW(settingsDrive) != DRIVE_FIXED) return false;
    FileHandle drive {CreateFileW(settingsDrive, FILE_READ_ATTRIBUTES | READ_CONTROL,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    return plainSettingsPath(drive.value, true, true);
}

bool vendorConfigurationExists()
{
    RegistryKey key;
    const auto status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, vendorSettings, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key.handle);
    if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND) return false;
    if (status != ERROR_SUCCESS) return true;
    DWORD values = 0;
    return RegQueryInfoKeyW(key.handle, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &values,
        nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS || values != 0;
}

SettingsState localSettingsState()
{
    const auto attributes = GetFileAttributesW(settingsDirectory);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        return GetLastError() == ERROR_FILE_NOT_FOUND ? SettingsState::absent : SettingsState::external;
    }
    FileHandle directory {CreateFileW(settingsDirectory, FILE_READ_ATTRIBUTES | READ_CONTROL,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (!plainSettingsPath(directory.value, true)) return SettingsState::external;

    // Even an empty pre-existing directory belongs to its creator. A manual XML,
    // legacy adapter option or edited default disqualifies our original preset.
    const std::filesystem::path folder(settingsDirectory);
    std::error_code error;
    const auto first = std::filesystem::directory_iterator(folder, error);
    if (error || first == std::filesystem::directory_iterator {} ||
        _wcsicmp(first->path().filename().c_str(), optionsFile) != 0) return SettingsState::external;
    auto next = first;
    next.increment(error);
    if (error || next != std::filesystem::directory_iterator {}) return SettingsState::external;

    FileHandle file {CreateFileW((folder / optionsFile).c_str(), GENERIC_READ | READ_CONTROL,
        FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    if (!plainSettingsPath(file.value, false)) return SettingsState::external;
    std::array<char, defaultOptions.size() + 1> data {};
    DWORD bytes = 0;
    return ReadFile(file.value, data.data(), static_cast<DWORD>(data.size()), &bytes, nullptr) &&
        std::string_view(data.data(), bytes) == defaultOptions ? SettingsState::managed : SettingsState::external;
}

DWORD publishDefaultSettings()
{
    if (!safeSettingsDrive()) return ERROR_ACCESS_DENIED;
    GUID id {};
    wchar_t suffix[39] {};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, 39)) return ERROR_GEN_FAILURE;
    const auto stage = std::filesystem::path(settingsDrive) / (std::wstring(L"Aurora VDD Settings ") + suffix);
    SecurityDescriptor directoryAcl;
    SecurityDescriptor fileAcl;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(settingsDirectoryAcl, SDDL_REVISION_1, &directoryAcl.value, nullptr) ||
        !ConvertStringSecurityDescriptorToSecurityDescriptorW(settingsFileAcl, SDDL_REVISION_1, &fileAcl.value, nullptr)) return GetLastError();
    SECURITY_ATTRIBUTES folderAttributes {sizeof(folderAttributes), directoryAcl.value, FALSE};
    if (!CreateDirectoryW(stage.c_str(), &folderAttributes)) return GetLastError();

    const auto path = stage / optionsFile;
    DWORD result = ERROR_SUCCESS;
    {
        SECURITY_ATTRIBUTES fileAttributes {sizeof(fileAttributes), fileAcl.value, FALSE};
        FileHandle file {CreateFileW(path.c_str(), GENERIC_WRITE, 0, &fileAttributes, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        DWORD bytes = 0;
        if (file.value == INVALID_HANDLE_VALUE ||
            !WriteFile(file.value, defaultOptions.data(), static_cast<DWORD>(defaultOptions.size()), &bytes, nullptr) ||
            !FlushFileBuffers(file.value)) result = GetLastError();
        else if (bytes != defaultOptions.size()) result = ERROR_WRITE_FAULT;
    }
    if (result == ERROR_SUCCESS) {
        if (vendorConfigurationExists()) result = ERROR_ALREADY_EXISTS;
        else if (MoveFileExW(stage.c_str(), settingsDirectory, MOVEFILE_WRITE_THROUGH)) return ERROR_SUCCESS;
        else result = GetLastError();
    }
    DeleteFileW(path.c_str());
    RemoveDirectoryW(stage.c_str());
    return result;
}

DWORD removeDefaultSettings(bool *removed = nullptr)
{
    if (removed) *removed = false;
    if (GetFileAttributesW(settingsDirectory) == INVALID_FILE_ATTRIBUTES || !safeSettingsDrive() ||
        localSettingsState() != SettingsState::managed) return ERROR_SUCCESS;
    const auto file = std::filesystem::path(settingsDirectory) / optionsFile;
    if (!DeleteFileW(file.c_str())) return GetLastError();
    if (removed) *removed = true;
    if (!RemoveDirectoryW(settingsDirectory) && GetLastError() != ERROR_DIR_NOT_EMPTY) return GetLastError();
    return ERROR_SUCCESS;
}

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

std::vector<wchar_t> deviceProperty(HDEVINFO list, SP_DEVINFO_DATA &entry, DWORD property, DWORD expectedType)
{
    DWORD bytes = 0;
    SetupDiGetDeviceRegistryPropertyW(list, &entry, property, nullptr, nullptr, 0, &bytes);
    if (!bytes || bytes % sizeof(wchar_t)) return {};
    std::vector<wchar_t> data(bytes / sizeof(wchar_t) + 2);
    DWORD type = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(list, &entry, property, &type,
            reinterpret_cast<BYTE *>(data.data()), bytes, nullptr) || type != expectedType) return {};
    return data;
}

std::vector<std::wstring_view> propertyStrings(const std::vector<wchar_t> &data)
{
    std::vector<std::wstring_view> result;
    if (!data.empty()) {
        for (auto p = data.data(); *p; p += wcslen(p) + 1) result.emplace_back(p);
    }
    return result;
}

std::wstring deviceString(HDEVINFO list, SP_DEVINFO_DATA &entry, DWORD property)
{
    const auto data = deviceProperty(list, entry, property, REG_SZ);
    return data.empty() ? L"" : data.data();
}

bool hasHardwareId(HDEVINFO list, SP_DEVINFO_DATA &entry)
{
    const auto ids = deviceProperty(list, entry, SPDRP_HARDWAREID, REG_MULTI_SZ);
    return std::ranges::any_of(propertyStrings(ids), isMttId);
}

DWORD probeOwned()
{
    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, 0)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    SP_DEVINFO_DATA entry {sizeof(entry)};
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        if (hasHardwareId(devices.handle, entry) && isAuroraDevice(devices.handle, entry)) return ERROR_SUCCESS;
    }
    const auto error = GetLastError();
    return error == ERROR_NO_MORE_ITEMS ? 1 : error;
}

DWORD findConflicts(std::vector<std::wstring> &names)
{
    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, DIGCF_PRESENT)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    SP_DEVINFO_DATA entry {sizeof(entry)};
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        const auto ids = deviceProperty(devices.handle, entry, SPDRP_HARDWAREID, REG_MULTI_SZ);
        const auto filters = deviceProperty(devices.handle, entry, SPDRP_UPPERFILTERS, REG_MULTI_SZ);
        if (!isThirdPartyIndirectDisplay(propertyStrings(ids), propertyStrings(filters),
                deviceString(devices.handle, entry, SPDRP_SERVICE))) continue;
        auto name = deviceString(devices.handle, entry, SPDRP_FRIENDLYNAME);
        if (name.empty()) name = deviceString(devices.handle, entry, SPDRP_DEVICEDESC);
        names.push_back(name.empty() ? L"未知虚拟显示适配器" : name);
    }
    const auto error = GetLastError();
    return error == ERROR_NO_MORE_ITEMS ? ERROR_SUCCESS : error;
}

DWORD confirmConflicts()
{
    std::vector<std::wstring> names;
    if (const auto status = findConflicts(names); status != ERROR_SUCCESS) return status;
    if (names.empty()) return ERROR_SUCCESS;
    std::wstring message = L"检测到其他虚拟显示适配器：\n";
    for (const auto &name : names) message += L"\n" + name;
    message += L"\n\n安装或更新 MttVDD 会短暂重启同类虚拟显示驱动并刷新屏幕，可能中断远程会话。是否继续？";
    return MessageBoxW(nullptr, message.c_str(), L"Aurora 虚拟显示器",
        MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES ? ERROR_SUCCESS : ERROR_CANCELLED;
}

DWORD stagePackage(const std::filesystem::path &inf, std::wstring &staged)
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
    if (result == ERROR_SUCCESS) staged = name;
    else if (name && isPublishedInf(name)) SetupUninstallOEMInfW(name, 0, nullptr);
    return result;
}

DWORD removeOwnedPackages(bool rebootPending, const std::wstring &only = {}, const std::wstring &keep = {})
{
    RegistryKey ledger;
    const auto opened = RegOpenKeyExW(HKEY_LOCAL_MACHINE, packageLedger, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &ledger.handle);
    if (opened == ERROR_FILE_NOT_FOUND) return ERROR_SUCCESS;
    if (opened != ERROR_SUCCESS) return opened;

    // Collect names first: deleting a value can reorder the remaining indices.
    std::vector<std::wstring> candidates;
    if (!only.empty()) {
        if (!isPublishedInf(only)) return ERROR_INVALID_DATA;
        candidates.push_back(only);
    } else {
        for (DWORD index = 0; ; ++index) {
            wchar_t name[MAX_PATH] {};
            DWORD length = MAX_PATH;
            const auto next = RegEnumValueW(ledger.handle, index, name, &length, nullptr, nullptr, nullptr, nullptr);
            if (next == ERROR_NO_MORE_ITEMS) break;
            if (next != ERROR_SUCCESS) return next;
            if (!isPublishedInf({name, length})) return ERROR_INVALID_DATA;
            if (!equalName(name, keep)) candidates.emplace_back(name, length);
        }
    }
    for (const auto &candidate : candidates) {
        const auto *name = candidate.c_str();
        wchar_t stored[MAX_PATH] {};
        DWORD type = 0, bytes = sizeof(stored);
        const auto read = RegQueryValueExW(ledger.handle, name, nullptr, &type, reinterpret_cast<BYTE *>(stored), &bytes);
        if (read == ERROR_FILE_NOT_FOUND) continue;
        if (read != ERROR_SUCCESS) return read;
        if (type != REG_SZ || bytes < sizeof(wchar_t) || bytes % sizeof(wchar_t) ||
            stored[bytes / sizeof(wchar_t) - 1] != L'\0') return ERROR_INVALID_DATA;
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
                    if (!keep.empty()) continue;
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
    if (!only.empty() || !keep.empty()) return ERROR_SUCCESS;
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

struct DisplaySnapshot : DisplayPaths {
    bool virtualModeAware = false;
    std::vector<TargetHdrRecord> hdr;
};

DWORD readActivePaths(DisplaySnapshot &snapshot)
{
    const auto status = readDisplayPaths(QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE, snapshot);
    snapshot.virtualModeAware = status == ERROR_SUCCESS;
    return snapshot.virtualModeAware ? status : readDisplayPaths(QDC_ONLY_ACTIVE_PATHS, snapshot);
}

// Windows 11 advanced-color packets from wingdi.h. Probe the ABI directly so
// older SDKs and applications without a Windows version manifest work too.
struct AdvancedColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 flags;
    DISPLAYCONFIG_COLOR_ENCODING colorEncoding;
    UINT32 bitsPerColorChannel;
    UINT32 activeColorMode;
};
struct SetHdrState {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    UINT32 enableHdr;
};
static_assert(sizeof(AdvancedColorInfo2) == 36 && sizeof(SetHdrState) == 24);
#if defined(NTDDI_WIN11_GA) && NTDDI_VERSION >= NTDDI_WIN11_GA
static_assert(sizeof(AdvancedColorInfo2) == sizeof(DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO_2));
static_assert(sizeof(SetHdrState) == sizeof(DISPLAYCONFIG_SET_HDR_STATE));
#endif

bool queryTargetHdr(LUID adapterId, UINT32 targetId, bool &supported, bool &enabled)
{
    AdvancedColorInfo2 info {{static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(15), sizeof(info), adapterId, targetId}};
    if (DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS) {
        supported = (info.flags & (1u << 4)) != 0; // highDynamicRangeSupported
        enabled = (info.flags & (1u << 5)) != 0;   // highDynamicRangeUserEnabled
        return true;
    }
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO legacy {{DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO,
        sizeof(legacy), adapterId, targetId}};
    if (DisplayConfigGetDeviceInfo(&legacy.header) != ERROR_SUCCESS) return false;
    supported = legacy.advancedColorSupported;
    enabled = legacy.advancedColorEnabled;
    return true;
}

LONG setTargetHdr(LUID adapterId, UINT32 targetId, bool enable)
{
    SetHdrState state {{static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(16), sizeof(state), adapterId, targetId}, enable};
    const auto status = DisplayConfigSetDeviceInfo(&state.header);
    if (status != ERROR_INVALID_PARAMETER && status != ERROR_NOT_SUPPORTED) return status;
    DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE legacy {{DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE,
        sizeof(legacy), adapterId, targetId}};
    legacy.enableAdvancedColor = enable;
    return DisplayConfigSetDeviceInfo(&legacy.header);
}

DWORD snapshotDesktop(DisplaySnapshot &snapshot)
{
    if (const auto status = readActivePaths(snapshot); status != ERROR_SUCCESS) return status;
    snapshot.hdr.clear();
    for (const auto &path : snapshot.paths) {
        const auto &target = path.targetInfo;
        TargetHdrRecord hdr {target.adapterId.HighPart, target.adapterId.LowPart, target.id};
        if (!queryTargetHdr(target.adapterId, target.id, hdr.hdrSupported, hdr.hdrEnabled)) continue;
        DISPLAYCONFIG_TARGET_DEVICE_NAME name {{DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,
            sizeof(name), target.adapterId, target.id}};
        if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS) hdr.monitorDevicePath = name.monitorDevicePath;
        snapshot.hdr.push_back(std::move(hdr));
    }
    return ERROR_SUCCESS;
}

void restoreHdrStates(const std::vector<TargetHdrRecord> &before)
{
    if (std::ranges::none_of(before, &TargetHdrRecord::hdrSupported)) return;
    bool confirmed = false;
    for (unsigned attempt = 0; attempt <= 5; ++attempt) {
        // Let DWM finish the mode switch, including after a successful HDR write.
        Sleep(150);
        DisplaySnapshot current;
        if (snapshotDesktop(current) != ERROR_SUCCESS) {
            confirmed = false;
            continue;
        }
        const auto actions = planHdrRestorations(before, current.hdr);
        const bool matches = actions.empty() && std::ranges::all_of(before, [&](const auto &saved) {
                if (!saved.hdrSupported) return true;
                const auto found = matchHdrTarget(saved, current.hdr);
                return found != current.hdr.end() && found->hdrSupported;
            });
        if (matches && (confirmed || attempt == 5)) return;
        confirmed = matches;
        if (attempt == 5) break;
        for (const auto &action : actions) {
            const auto status = setTargetHdr({action.adapterLow, action.adapterHigh}, action.targetId, action.enableHdr);
            if (status != ERROR_SUCCESS) OutputDebugStringW((L"Aurora HDR restore returned " +
                std::to_wstring(status) + L" for target " + std::to_wstring(action.targetId) + L"\n").c_str());
        }
    }
    OutputDebugStringW(L"Aurora could not confirm all saved HDR states after the display change.\n");
}

DWORD countMttOutputs(const DisplayPaths &snapshot, bool ownedOnly, unsigned &count)
{
    count = 0;
    std::set<std::tuple<LONG, DWORD, UINT32>> targets;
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
            targets.emplace(target.adapterId.HighPart, target.adapterId.LowPart, target.id);
        }
    }
    count = static_cast<unsigned>(targets.size());
    return ERROR_SUCCESS;
}

bool sameSignedDriver(HDEVINFO devices, SP_DEVINFO_DATA &entry, std::wstring *activeInf = nullptr)
{
    RegistryKey key {SetupDiOpenDevRegKey(devices, &entry, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_QUERY_VALUE)};
    if (key.handle == reinterpret_cast<HKEY>(INVALID_HANDLE_VALUE)) {
        key.handle = nullptr;
        return false;
    }
    wchar_t name[MAX_PATH] {};
    DWORD bytes = sizeof(name);
    if (RegGetValueW(key.handle, nullptr, L"InfPath", RRF_RT_REG_SZ, nullptr, name, &bytes) != ERROR_SUCCESS ||
        !isPublishedInf(name)) return false;
    wchar_t windows[MAX_PATH] {};
    const auto length = GetWindowsDirectoryW(windows, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    const auto path = std::filesystem::path(windows) / L"INF" / name;
    wchar_t stored[MAX_PATH] {};
    const bool verified = matchesHash(readPackageFile(path), packageHashes.front()) &&
        SetupGetInfDriverStoreLocationW(path.c_str(), nullptr, nullptr, stored, MAX_PATH, nullptr) &&
        matchesHash(readPackageFile(std::filesystem::path(stored).parent_path() / packageFiles.back()), packageHashes.back());
    if (verified && activeInf) *activeInf = name;
    return verified;
}

bool deviceNeedsRestart(HDEVINFO devices, SP_DEVINFO_DATA &device)
{
    SP_DEVINSTALL_PARAMS_W params {sizeof(params)};
    return SetupDiGetDeviceInstallParamsW(devices, &device, &params) &&
        (params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART)) != 0;
}

DWORD reloadAdapter(HDEVINFO devices, SP_DEVINFO_DATA &device, bool &requested)
{
    DisplaySnapshot active;
    if (const auto status = readActivePaths(active); status != ERROR_SUCCESS) return status;
    unsigned inUse = 0;
    if (const auto status = countMttOutputs(active, true, inUse); status != ERROR_SUCCESS) return status;
    if (inUse) return ERROR_BUSY;

    SP_PROPCHANGE_PARAMS change {{sizeof(SP_CLASSINSTALL_HEADER), DIF_PROPERTYCHANGE}, DICS_PROPCHANGE, DICS_FLAG_GLOBAL, 0};
    if (!SetupDiSetClassInstallParamsW(devices, &device, &change.ClassInstallHeader, sizeof(change))) return GetLastError();
    requested = true;
    const bool reloaded = SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, devices, &device);
    const auto status = reloaded ? ERROR_SUCCESS : GetLastError();
    SetupDiSetClassInstallParamsW(devices, &device, nullptr, 0);
    return deviceNeedsRestart(devices, device) ? ERROR_SUCCESS_REBOOT_REQUIRED : status;
}

LONG applySavedLayout(const DisplaySnapshot &original)
{
    if (original.paths.empty()) return ERROR_NOT_READY;
    auto paths = original.paths;
    auto modes = original.modes;
    constexpr UINT32 flags = SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE;
    const auto apply = [&](UINT32 options) {
        return SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
            static_cast<UINT32>(modes.size()), modes.data(), options);
    };
    if (original.virtualModeAware) {
        const auto status = apply(flags | SDC_VIRTUAL_MODE_AWARE);
        if (status == ERROR_SUCCESS) return status;
        // The legacy API expects full-width indices and only source/target modes.
        modes.clear();
        std::vector<UINT32> indexes(original.modes.size(), DISPLAYCONFIG_PATH_MODE_IDX_INVALID);
        for (size_t i = 0; i < original.modes.size(); ++i) {
            if (original.modes[i].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_DESKTOP_IMAGE) continue;
            indexes[i] = static_cast<UINT32>(modes.size());
            modes.push_back(original.modes[i]);
        }
        const auto legacyIndex = [&](const auto &endpoint, UINT32 packedIndex, DISPLAYCONFIG_MODE_INFO_TYPE type) {
            // Some drivers return packed indices without setting SUPPORT_VIRTUAL_MODE.
            for (const UINT32 index : {packedIndex, endpoint.modeInfoIdx}) {
                if (index >= original.modes.size()) continue;
                const auto &mode = original.modes[index];
                if (mode.infoType == type && mode.id == endpoint.id &&
                    mode.adapterId.LowPart == endpoint.adapterId.LowPart &&
                    mode.adapterId.HighPart == endpoint.adapterId.HighPart) return indexes[index];
            }
            return UINT32 {DISPLAYCONFIG_PATH_MODE_IDX_INVALID};
        };
        for (auto &path : paths) {
            path.sourceInfo.modeInfoIdx = legacyIndex(path.sourceInfo, path.sourceInfo.sourceModeInfoIdx,
                DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE);
            if (path.sourceInfo.modeInfoIdx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID) return ERROR_INVALID_DATA;
            path.targetInfo.modeInfoIdx = legacyIndex(path.targetInfo, path.targetInfo.targetModeInfoIdx,
                DISPLAYCONFIG_MODE_INFO_TYPE_TARGET);
            path.flags &= ~DISPLAYCONFIG_PATH_SUPPORT_VIRTUAL_MODE;
        }
    }
    return apply(flags);
}

DWORD restoreDesktop(const DisplaySnapshot &original)
{
    DisplaySnapshot active;
    unsigned extended = 0;
    auto status = readActivePaths(active);
    if (status == ERROR_SUCCESS) status = countMttOutputs(active, true, extended);
    if (status == ERROR_SUCCESS && extended) {
        status = applySavedLayout(original);
        if (status == ERROR_SUCCESS) status = readActivePaths(active);
        if (status == ERROR_SUCCESS) status = countMttOutputs(active, true, extended);
        if (status == ERROR_SUCCESS && extended) status = ERROR_NOT_READY;
    }
    restoreHdrStates(original.hdr);
    return status;
}

DWORD waitForOutputs(const DisplaySnapshot &original, unsigned minimum, bool rebootPending, DWORD failure)
{
    for (int attempt = 0; attempt < (rebootPending ? 1 : 40); ++attempt) {
        DisplayPaths all;
        unsigned count = 0;
        if (readDisplayPaths(QDC_ALL_PATHS, all) == ERROR_SUCCESS &&
            countMttOutputs(all, true, count) == ERROR_SUCCESS && count >= minimum) {
            if (const auto restored = restoreDesktop(original); restored != ERROR_SUCCESS) return restored;
            if (readDisplayPaths(QDC_ALL_PATHS, all) == ERROR_SUCCESS &&
                countMttOutputs(all, true, count) == ERROR_SUCCESS && count >= minimum) {
                return rebootPending ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS;
            }
        }
        if (!rebootPending) Sleep(100);
    }
    if (const auto restored = restoreDesktop(original); restored != ERROR_SUCCESS) return restored;
    return rebootPending ? ERROR_SUCCESS_REBOOT_REQUIRED : failure;
}

DWORD removeAdapter()
{
    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, 0)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    std::vector<SP_DEVINFO_DATA> owned;
    bool foreign = false;
    SP_DEVINFO_DATA entry {sizeof(entry)};
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        if (!hasHardwareId(devices.handle, entry)) continue;
        if (isAuroraDevice(devices.handle, entry)) owned.push_back(entry);
        else foreign = true;
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) return GetLastError();
    DisplaySnapshot original;
    if (!owned.empty()) {
        if (const auto status = snapshotDesktop(original); status != ERROR_SUCCESS) return status;
        unsigned inUse = 0;
        if (const auto status = countMttOutputs(original, true, inUse); status != ERROR_SUCCESS) return status;
        if (inUse) return ERROR_BUSY;
    }

    bool needsRestart = false;
    for (auto &device : owned) {
        if (!SetupDiCallClassInstaller(DIF_REMOVE, devices.handle, &device)) {
            const auto error = GetLastError();
            restoreHdrStates(original.hdr);
            return error;
        }
        needsRestart |= deviceNeedsRestart(devices.handle, device);
    }
    restoreHdrStates(original.hdr);
    const auto result = removeOwnedPackages(needsRestart);
    if (result != ERROR_SUCCESS) return result;
    if (needsRestart) return ERROR_SUCCESS_REBOOT_REQUIRED;
    return foreign ? ERROR_SUCCESS : removeDefaultSettings();
}

DWORD installAdapter(const std::filesystem::path &folder, bool unattended, bool interactive)
{
    DisplayPaths available;
    if (const auto result = readDisplayPaths(QDC_ALL_PATHS, available); result != ERROR_SUCCESS) return result;
    unsigned ready = 0;
    if (const auto result = countMttOutputs(available, false, ready); result != ERROR_SUCCESS) return result;

    DeviceSet devices {SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, DIGCF_PRESENT)};
    if (devices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    SP_DEVINFO_DATA entry {sizeof(entry)};
    SP_DEVINFO_DATA existing {sizeof(existing)};
    unsigned owned = 0;
    for (DWORD index = 0; SetupDiEnumDeviceInfo(devices.handle, index, &entry); ++index) {
        if (!hasHardwareId(devices.handle, entry)) continue;
        if (!isAuroraDevice(devices.handle, entry)) return ready ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS;
        existing = entry;
        ++owned;
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) return GetLastError();
    // A global driver default cannot be applied selectively to multiple
    // adapters. Leave an ambiguous or already working installation alone.
    if (owned > 1 || (!owned && ready)) return ready ? ERROR_SUCCESS : ERROR_ALREADY_EXISTS;
    const bool registered = owned == 1;

    DeviceSet allDevices {SetupDiGetClassDevsW(&displayClass, nullptr, nullptr, 0)};
    if (allDevices.handle == INVALID_HANDLE_VALUE) return GetLastError();
    bool foreign = false;
    for (DWORD index = 0; SetupDiEnumDeviceInfo(allDevices.handle, index, &entry); ++index) {
        if (hasHardwareId(allDevices.handle, entry) && !isAuroraDevice(allDevices.handle, entry)) foreign = true;
    }
    if (GetLastError() != ERROR_NO_MORE_ITEMS) return GetLastError();

    const auto settings = !foreign && !vendorConfigurationExists() && safeSettingsDrive()
        ? localSettingsState() : SettingsState::external;
    const auto plan = planInstall(settings, !foreign, registered,
        registered && sameSignedDriver(devices.handle, existing), ready);
    auto minimum = plan.minimum;
    if (plan.ready) return ERROR_SUCCESS;
    const bool reloadOnly = plan.reload;
    if (interactive) {
        if (const auto status = confirmConflicts(); status != ERROR_SUCCESS) return status;
    }

    DisplaySnapshot original;
    if (const auto status = snapshotDesktop(original); status != ERROR_SUCCESS) return status;
    unsigned inUse = 0;
    if (const auto status = countMttOutputs(original, true, inUse); status != ERROR_SUCCESS) return status;
    if (inUse) return ERROR_BUSY;

    DriverStagingDirectory staging;
    if (!reloadOnly) {
        if (const auto status = staging.prepare(folder); status != ERROR_SUCCESS) return status;
    }
    DeviceSet created {registered ? INVALID_HANDLE_VALUE : SetupDiCreateDeviceInfoList(&displayClass, nullptr)};
    if (!registered && created.handle == INVALID_HANDLE_VALUE) return GetLastError();

    bool published = false;
    if (plan.publish) {
        const auto status = publishDefaultSettings();
        if (status == ERROR_ALREADY_EXISTS || status == ERROR_FILE_EXISTS) {
            // Another installer supplied explicit settings before we published.
            if (ready && !plan.upgrade) return ERROR_SUCCESS;
            minimum = 1;
        } else if (status != ERROR_SUCCESS) {
            return status;
        } else {
            published = true;
        }
    }
    std::wstring staged;
    bool deviceCreated = false;
    bool driverChanged = false;
    const auto rollback = [&](DWORD failure) {
        bool settingsRemoved = false;
        const auto settingsStatus = published ? removeDefaultSettings(&settingsRemoved) : ERROR_SUCCESS;
        const auto restored = driverChanged ? restoreDesktop(original) : ERROR_SUCCESS;
        if (deviceCreated) {
            const bool removed = SetupDiCallClassInstaller(DIF_REMOVE, created.handle, &entry);
            const auto error = removed ? ERROR_SUCCESS : GetLastError();
            const auto layout = restoreDesktop(original);
            if (error != ERROR_SUCCESS) return error;
            if (layout != ERROR_SUCCESS) return layout;
        }
        if (restored != ERROR_SUCCESS) return restored;
        if (deviceCreated && !staged.empty()) {
            if (const auto status = removeOwnedPackages(false, staged); status != ERROR_SUCCESS) return status;
        }
        if (settingsStatus != ERROR_SUCCESS) return settingsStatus;
        if (registered && settingsRemoved && driverChanged) {
            bool requested = false;
            const auto reloaded = reloadAdapter(devices.handle, existing, requested);
            if (requested) {
                if (const auto status = restoreDesktop(original); status != ERROR_SUCCESS) return status;
            }
            if (reloaded != ERROR_SUCCESS && reloaded != ERROR_SUCCESS_REBOOT_REQUIRED) return reloaded;
        }
        return failure;
    };

    if (reloadOnly) {
        const auto reloaded = reloadAdapter(devices.handle, existing, driverChanged);
        if (reloaded != ERROR_SUCCESS && reloaded != ERROR_SUCCESS_REBOOT_REQUIRED) return rollback(reloaded);
        const auto status = waitForOutputs(original, minimum, reloaded == ERROR_SUCCESS_REBOOT_REQUIRED,
            ERROR_NOT_READY);
        return status == ERROR_SUCCESS || status == ERROR_SUCCESS_REBOOT_REQUIRED ? status : rollback(status);
    }

    if (!registered) {
        entry = {sizeof(entry)};
        if (!SetupDiCreateDeviceInfoW(created.handle, L"Display", &displayClass, L"Aurora Virtual Display",
                nullptr, DICD_GENERATE_ID, &entry) ||
            !SetupDiSetDeviceRegistryPropertyW(created.handle, &entry, SPDRP_HARDWAREID,
                reinterpret_cast<const BYTE *>(hardwareId), sizeof(hardwareId)) ||
            !SetupDiCallClassInstaller(DIF_REGISTERDEVICE, created.handle, &entry)) return rollback(GetLastError());
        deviceCreated = true;
        BYTE ownership = static_cast<BYTE>(DEVPROP_TRUE);
        if (!SetupDiSetDevicePropertyW(created.handle, &entry, &addedByAurora, DEVPROP_TYPE_BOOLEAN,
                &ownership, sizeof(ownership), 0)) {
            return rollback(GetLastError());
        }
        driverChanged = true;
    }
    const auto inf = staging.inf();
    if (const auto status = stagePackage(inf, staged); status != ERROR_SUCCESS) return rollback(status);

    BOOL needsRestart = FALSE;
    const bool updated = UpdateDriverForPlugAndPlayDevicesW(nullptr, hardwareId, inf.c_str(),
        unattended ? INSTALLFLAG_NONINTERACTIVE : 0, &needsRestart);
    DWORD failure = updated ? ERROR_NOT_READY : GetLastError();
    driverChanged = true; // A failed update can also restart sibling UMDF devices.
    if (!updated && registered && failure == ERROR_NO_MORE_ITEMS && sameSignedDriver(devices.handle, existing)) {
        // A repair can already have the pinned package, with its device stopped.
        const auto reloaded = reloadAdapter(devices.handle, existing, driverChanged);
        if (reloaded == ERROR_SUCCESS_REBOOT_REQUIRED) needsRestart = TRUE;
        else if (reloaded != ERROR_SUCCESS) return rollback(reloaded);
        failure = ERROR_NOT_READY;
    } else if (!updated) return rollback(failure);
    const auto status = waitForOutputs(original, minimum, needsRestart != FALSE, failure);
    if (status == ERROR_SUCCESS_REBOOT_REQUIRED) return status;
    if (status != ERROR_SUCCESS) return rollback(status);
    if (plan.upgrade) {
        std::wstring activeInf;
        if (!sameSignedDriver(devices.handle, existing, &activeInf) ||
            (!staged.empty() && !equalName(activeInf, staged))) return rollback(ERROR_INVALID_DATA);
        return removeOwnedPackages(false, {}, activeInf);
    }
    return ERROR_SUCCESS;
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int)
{
    std::wstring executable(32768, L'\0');
    const DWORD size = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!size || size >= executable.size()) return ERROR_BAD_PATHNAME;
    executable.resize(size);
    const auto executablePath = std::filesystem::path(executable);
    const auto action = parseCommandLine(executablePath.filename().wstring(), arguments);
    if (action == CommandAction::invalid) return ERROR_INVALID_PARAMETER;
    if (action == CommandAction::probeOwned) return static_cast<int>(probeOwned());
    if (action == CommandAction::probeConflicts) {
        std::vector<std::wstring> names;
        const auto status = findConflicts(names);
        return status == ERROR_SUCCESS ? static_cast<int>(names.empty()) : static_cast<int>(status);
    }
    const bool unattended = action == CommandAction::installSetupSilent || action == CommandAction::removeSetupSilent;
    const bool quiet = action != CommandAction::installInteractive && action != CommandAction::removeInteractive;
    const bool removing = action == CommandAction::removeInteractive || action == CommandAction::removeSetup ||
        action == CommandAction::removeSetupSilent;
    const auto folder = quiet ? executablePath.parent_path()
        : executablePath.parent_path() / L"Components" / L"VirtualDisplay";

    // The installed and portable launchers share the same machine-wide registration.
    const HANDLE lock = CreateMutexW(nullptr, FALSE, L"Global\\AuroraVirtualDisplayInstall");
    if (!lock) return static_cast<int>(GetLastError());
    const DWORD wait = WaitForSingleObject(lock, 30000);
    DWORD result = ERROR_BUSY;
    if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
        if (unattended) SetupSetNonInteractiveMode(TRUE);
        result = removing ? removeAdapter() : installAdapter(folder, unattended, !quiet);
        ReleaseMutex(lock);
    }
    CloseHandle(lock);

    if (!quiet && result != ERROR_CANCELLED) {
        const bool succeeded = result == ERROR_SUCCESS || result == ERROR_SUCCESS_REBOOT_REQUIRED;
        std::wstring message;
        if (result == ERROR_BUSY) message = removing
            ? L"虚拟屏仍在使用。请先退出关屏模式并结束远控，再移除驱动。"
            : L"虚拟屏仍在使用。请先结束正在使用虚拟屏的会话，再安装或修复驱动。";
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
