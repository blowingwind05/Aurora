# Native desktop preferences

Compile `DesktopPreferences.cpp` as C++17 and link Qt Core (Qt 5.15 or Qt 6).
Include `DesktopPreferences.h` and use the `Aurora::Preferences` namespace.
The two stores accept an absolute Aurora directory. Their default constructor
uses `defaultDirectory()`. Pass a temporary directory explicitly in tests.

## Shared files

On Windows the directory is `%LOCALAPPDATA%/Aurora`. On macOS it is
`~/Library/Application Support/Aurora`, which is where .NET 9 resolves both
application-data folders. Qt Core resolves the base directory without using the
Qt application's name or organization.
[Qt path reference](https://doc.qt.io/qt-6/qstandardpaths.html)
[.NET 9 macOS path implementation](https://github.com/dotnet/runtime/blob/v9.0.0/src/libraries/System.Private.CoreLib/src/System/Environment.GetFolderPathCore.Unix.cs#L88-L94)

| File | API | Legacy format and fresh value |
| --- | --- | --- |
| `exit-on-close` | `closeToTray()`, `setCloseToTray(bool)` | File presence means exit on close. Fresh profiles prefer the tray when a tray is available. |
| `host-sleep-mode` | `sleepMode()`, `setSleepMode(SleepMode)` | Text with the case-sensitive values `System`, `OnAc`, or `Always`. Missing or invalid text gives `System`. |
| `allow-managed-host` | `managedHostAllowed()`, `setManagedHostAllowed(bool)` | File presence means allowed. Fresh profiles start disabled. |
| `startup-initialized` | `startupInitialized()`, `claimStartupInitialization()` | File presence records that the startup default was claimed. It also preserves an existing user's opt-out. |
| `stream-preferences.json` | `read()`, `set(option, value)`, `reset()` on `StreamPreferences` | JSON object with string-valued overrides, capped at 16 KiB. Fresh profiles follow the host resolution at 60 FPS with a 10,000 kbps estimate. |

The startup integration should check platform support before claiming initialization.
Only `StartupClaim::Claimed` allows the caller to apply the first-run default.
Apply it only when the operating system reports that there is no registration.
For an explicit startup change, proceed after either `Claimed` or
`AlreadyInitialized`. Read the actual enabled state from the platform
integration. The caller also owns tray availability, sleep assertions, and
host lifecycle.

`StreamPreferences::read()` returns one snapshot. Use `snapshot.value("bitrate")`
for the effective estimate or explicit value, and `snapshot.overrides` when only
explicit, validated values are needed. Each write returns its persistence result.
A stream `set()` rejects invalid values and preserves other JSON entries.
Unreadable, malformed, and oversized files give effective defaults. An explicit
`reset()` can replace an invalid file with an empty JSON object. A caller that
wants a session-only change after a failed save can keep that value in memory.

## Playback and session controls

Take one snapshot for both launch outputs. Pass coordinator-owned per-host
values to `withHostOverrides()`. Valid host values take precedence over
persisted values except for `capture-system-keys`, which belongs to the
controller across all devices. Invalid entries leave the base value in effect.

The Input tab stores `always` (default), `fullscreen` or `never`. Only the
focused video surface can forward system shortcuts. During playback the
launcher also sends `aurora-system-keys/1 <mode>` over the existing worker
input channel. The player releases held keys before applying a different
mode. Ordinary text input remains available in all three modes.

```cpp
const auto playback = streamPreferences.read().withHostOverrides(hostOverrides);
view.launchOptions = playback.launchOptions();
view.sessionPreferences = playback.sessionControlSnapshot();
```

AuroraStream applies viewer and bundled defaults when starting the engine.
Following the host leaves resolution negotiation to Moonlight. The V-Sync
and HDR compatibility rules affect only the launch arguments. The session
JSON is the original control subset with string-valued preferences and the
effective bitrate estimate when no explicit bitrate is set.

For a complete worker line, call `SessionControlChange::fromLine(line)` with
its line terminator removed. For the supervisor's option/value signal, pass
`{option, value}` directly to `StreamPreferences::applySessionControlChange()`
to save to the base file. The result distinguishes `Ignored`, `Saved`, and
`SaveFailed`. To keep a valid change in a host or session scope, use
`SessionControlChange::isValid()` and update the coordinator's override map.

## Coexistence

Migration uses the existing files directly. Reads leave files untouched and
recheck disk on every call. Marker updates touch one file, startup claims use
exclusive creation, and text and JSON saves use atomic replacement. Stream writes
lock out other Qt writers while reading and updating the latest copy.

The installed C# app keeps some preferences in memory. Restart it to refresh
those values. Its stream store can replace the full JSON object from a stale
snapshot, so use one app at a time to edit stream preferences when both versions
are running.

## Offline fixtures

From the repository root, point `CMAKE_PREFIX_PATH` at a Qt 5.15 or Qt 6 SDK.
On Windows, put that SDK's `bin` directory on `PATH` so the fixture can load Qt Core.

```sh
cmake -S desktop/app/src/preferences -B build/preferences -DCMAKE_PREFIX_PATH="/path/to/Qt/SDK"
cmake --build build/preferences --config Release
cmake -E chdir build/preferences ctest -C Release --output-on-failure
```

The fixtures create and remove temporary profiles in the build directory. They
check defaults without writes, legacy marker/text/JSON contents, round trips,
startup claims, changes after construction, and blocked or invalid writes.
The playback fixtures also check launch selectors, per-host precedence,
the session JSON schema, and the worker change protocol. They use Qt Core
only and require no installed Aurora instance, startup registration,
account, or running host.
