// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string>

namespace Aurora::Host {

// The desktop, portable host and service share one managed profile.
// Keep the existing on-disk keys and authenticated loopback routes stable.
inline constexpr unsigned short AdminPort = 48990;
inline constexpr char HostCertificateFile[] = "credentials/cacert.pem";
struct ManagedOption { const char *key; const char *value; };
inline constexpr ManagedOption ManagedProfile[] = {
    {"port", "48989"},
    {"address_family", "both"},
    {"origin_web_ui_allowed", "pc"},
    {"lan_encryption_mode", "2"},
    {"wan_encryption_mode", "2"},
    {"upnp", "disabled"},
    {"system_tray", "disabled"},
    {"cert", HostCertificateFile},
    {"pkey", "credentials/cakey.pem"},
    {"file_state", "sunshine_state.json"},
    {"credentials_file", "account.json"},
    {"file_apps", "apps.json"},
    {"log_path", "sunshine.log"},
};

inline std::string initialConfig()
{
    std::string text;
    for (const auto &[key, value] : ManagedProfile)
        text.append(key).append(" = ").append(value).push_back('\n');
    return text;
}

inline constexpr char SettingsPath[] = "/api/config";
inline constexpr char WallpaperPath[] = "/api/aurora/wallpaper";
inline constexpr char PairingPath[] = "/api/pin";
inline constexpr char GrantPath[] = "/api/aurora/client-grant";
inline constexpr char ExpireGrantsPath[] = "/api/aurora/client-grant/expire";
} // namespace Aurora::Host
