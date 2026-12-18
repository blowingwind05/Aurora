# Desktop host management

The desktop application owns the host lifecycle, its local configuration and
the authenticated management client. `Aurora::HostLifecycle` coordinates either
the bundled child process or the installed Windows service. The executable
entry point and service code live in [runtime/host](../../../runtime/host).

## Controller interface

Add this directory with `add_subdirectory`, link `Aurora::HostLifecycle`, and
include `LifecycleController.h`. Construct a `LifecycleController` with the
`HostLayout` returned by `HostLayout::installed()`. The owner calls `start()`
when the user has enabled the bundled host. Construction starts only the worker
event loop.

- Use `start()`, `restart()`, `stop()`, and `shutdown()` on the controller's
  Qt event-loop thread. Each returns whether it queued a new request. A start
  from `Failed` retries. Restart is available from `Ready`. A new start during
  stop waits for cleanup before launching.
- Read `state()` on `stateChanged()`. It gives the request number, phase, error
  message, and `cleanupPending`. Phases are `Stopped`, `Starting`, `Ready`,
  `Restarting`, `Stopping`, and `Failed`. A failed stop retains the host and its
  profile lease so a later stop or start can retry cleanup.
- Call `shutdown()` and wait for `shutdownFinished()` before closing the
  application's event loop. Destruction also queues worker cleanup. The owner
  can use the state signal for app state and sleep assertions.

Every fresh launch checks the managed port family before staging a profile.
Windows inspects TCP listeners and UDP bindings for IPv4 and IPv6. macOS probes
the IPv4 wildcard binds used by the legacy launcher. The check is a snapshot
of port occupancy. The companion opens its own sockets afterward.

The worker owns profile preparation, subprocess launch and waits, port checks,
admin requests, and cleanup. It uses `HostAdminClient::readConfig` with the current
launch credential. `Ready` requires pinned, authenticated config readback and
a still-running child. Startup allows up to 60 seconds after the launch
handshake. A missing certificate or a transport failure can be retried.
An HTTP authorization or config response failure ends startup and cleans up.

Stop or shutdown invalidates older readiness results immediately and cancels
pending admin work on the worker. A synchronous subprocess call finishes on
the worker before queued cleanup can take over. Exit code `42` from a ready
launch causes a fresh launch and authentication. A second automatic request
within 30 seconds fails the lifecycle so the owner can retry explicitly.

## Bundled settings projection

The settings API is available on the same controller. `State::settingsSession` is
the QML session string for the current authenticated launch, including launches
initiated by exit code `42`. It clears when leaving `Ready`. The worker retains
the original pinned `HostAdminClient` for that launch.

- `bool readSettings(SettingsReadCompletion)` fetches a fresh view. If accepted, its
  callback receives a `SettingsReadResult` on the controller thread. On success,
  publish `snapshot->config` as `host.settings.config` and
  `snapshot->version.session` as `host.settings.session`. The JSON shape is the
  existing `{options, values, privacy}` projection. Keep the full
  `SettingsVersion` in C++ alongside the published projection.
- `bool saveSettings(SettingsEdit, SettingsSaveCompletion)` accepts the version of
  the view the edit came from, the QML request `id`, and the `changes` JSON object.
  At command admission, match `hostSettingsSave.session` to the published session and
  capture the published version. The revision stays in C++. The existing QML
  command envelope stays `{session, id, changes}`.
- `SettingsSaveResult::receiptForQml()` returns `{id, saved, errors}`. If the callback
  still belongs to the published session, publish the receipt and any returned
  snapshot together, and adopt the snapshot's new version. Use
  `SettingsSaveResult::submitted` to match callbacks to their original view.
  Use `refreshRequired` to trigger a fresh read when POST may have reached the
  host and readback did not confirm its state.
- Both methods return `false` without a callback when the host has no ready
  session, another settings operation is in flight, or the controller is closing.
  `settingsBusy()` reports an accepted operation until completion or cancellation.
  The caller owns publication of the settings page's busy flag. An accepted edit
  with an old session or revision receives a `Stale` receipt. Stop and restart
  cancel pending callbacks and revoke the old token.

Saves use the managed catalog gate, merge accepted fields over a fresh GET,
and POST one payload. An externally changed submitted field rejects the edit
before POST. Unedited upstream fields are carried forward. A writer outside
the controller can still race the endpoint between GET and POST. The receipt
acknowledges preferences and catalog options only when their respective groups
match authenticated readback. Unsupported or invalid fields have per-field errors.
Bundled config transport currently projects `privacy: null`; the display privacy
controls require the separate privacy endpoint.

## Forwarding a supervisor-approved pairing

On the controller thread, capture `state().settingsSession` for the authenticated
launch and pass it to both calls.

- `readPendingPairings(session, PendingCompletion)` performs the read-only lookup.
  Correlate its untrusted metadata in the coordinator.
- `approvePairing(session, SupervisorPairingApproval::authorized(id, pin, name),
  ApprovalCompletion)` dispatches the exact approval after the coordinator's
  supervisor authorization. Reuse the session captured for that approval.

These calls share `adminBusy()` with settings and reuse the authenticated client.
A stale session returns `StaleSession` without sending HTTP. Stop or restart
invalidates the session, cancels pending completion, and fences approvals that
have yet to transmit. An approval already sent to the server can have taken
effect when cancellation is reported. The caller owns enrollment decisions and
any retry or reconciliation.

## Native Sunshine configuration

`Aurora::HostConfig` is a C++17 static library using Qt Core. Its resource embeds
[`SunshineOptions.json`](SunshineOptions.json) directly. The desktop and host
share managed defaults through [AuroraHostContract.h](../../../runtime/host/AuroraHostContract.h).

### C++ API

Add this directory with `add_subdirectory` in the consuming project, link
`Aurora::HostConfig`, and include `HostSettings.h`. The functions are in
`Aurora::Host`.

- `managedOptions()` returns the bundled profile's fixed values. The caller passes the
  selected host's managed status to `configForQml` and `validateChanges`.
- `configForQml(config, managed, privacy)` returns the QML `state.config` object with
  `options`, `values`, and nullable `privacy`. Pass decoded configuration JSON and an
  optional `parsePrivacySettings(privacyReply)` result.
- `validateChanges(qmlChanges, managed)` accepts the QML `changes` object and returns
  `preferences()`, `options()`, and per-field `errors()`. Accepted values are normalized
  strings. An empty option value clears that key. Choices and ordinary toggles allow
  upstream values beyond the catalog's display choices.
- Process accepted preferences first. Call `resolvePreferences(changes, currentConfig,
  currentPrivacy, error)` to fill omitted fields from the initial snapshot. Call
  `mergePreferences(freshConfig, update, freshPrivacy, error)` with a fresh baseline
  before submitting the payload. Both functions return `std::nullopt` on failure and
  fill `error`. An empty preferences group returns `std::nullopt` with an empty error.
  A display update requires the corresponding privacy snapshots.
- For a nonempty options group, call `mergeOptions(freshConfig, changes)` with the latest
  config after the preference attempt. The merges remove the response metadata
  `status`, `version`, and `platform` and retain untouched JSON values, including unknown
  options. The projection uses the decoded values supplied by Qt. For non-string
  numeric or compound values, their displayed text uses Qt's compact JSON formatting.
- After the caller submits each payload, `verifyPreferences(actualConfig, update,
  actualPrivacy)` and `verifyOptions(actualConfig, changes)` return an empty string on
  matching readback. Report a group error against every key in that group and proceed
  with the other group independently. The caller owns the request envelope, transport,
  scheduling, and publishing of the QML save result.

## Bundled Sunshine host

`Aurora::HostProcess` implements profile preparation and the subprocess handshake
for AuroraHost. It uses `Aurora::HostConfig` to prepare the local profile.

### Interface

Add this directory with `add_subdirectory`, link `Aurora::HostProcess`, and include
`BundledHost.h`. The API is in `Aurora::Host`.

- `HostLayout::installed()` resolves the layout from the application executable
  directory and the user's local application-data directory. Windows launches
  `Components/Host/AuroraHost.exe` from its payload directory. macOS 14.2+
  launches `Contents/Helpers/AuroraHost.app/Contents/MacOS/AuroraHost` with the
  helper's `Resources` directory as its working directory. Both use the user's
  `Aurora/Sunshine/Bundled/config` profile. `forDirectories` takes explicit roots
  for packaging tools and offline fixtures.
- `prepareBundledProfile(layout, error)` creates the profile if needed, takes the
  native `running.lock` lease, and publishes a new `sunshine.conf` only when it
  is missing. Existing config files are preserved byte for byte. Account and
  pairing-state paths must be separate files. The check rejects symbolic links and
  hard-link aliases using metadata. The preparer creates no certificates, accounts,
  or pairing state.
- `BundledHost host(layout)` uses the native backend. Keep it on a worker thread
  with a Qt event loop and serialize calls. `start(error)` stages the profile.
  AuroraHost applies managed values from `AuroraHostContract.h` on startup. These
  include the fixed port, certificate and key locations, `account.json`, and
  `sunshine_state.json`. Keep profile staging leases and active host ownership
  separate by releasing any standalone `PreparedProfile` before calling `start`.
- The Windows backend creates a dedicated manual-reset stop event and attaches
  the child to a kill-on-close job before writing stdin. The macOS backend
  establishes a dedicated process group. The launch frame is exactly 64 ASCII
  hex bytes with no terminator. Windows closes stdin after the frame and
  signals its event to stop. macOS holds stdin open and closes it to stop.
- `launchPassword()` returns the in-memory frame after a successful handshake
  and while the child is running. When the companion has created its public
  certificate, the lifecycle owner can hand off directly to the separate admin
  module with `HostAdminClient::open(host.layout().profileDirectory(),
  host.launchPassword(), error)`. Dispose the admin client when stopping the host or observing its exit.
- `stop(error)` revokes password access, waits up to 11 seconds after requesting
  graceful shutdown, and allows three seconds to reap after a forced stop. The
  lock stays held while a child remains unreaped. `exitCode()` observes normal
  exit and exposes the companion's restart request code `42` for the owner.

The owner still needs to wire the port-occupancy preflight, pinned HTTPS readiness
and authenticated config read, restart scheduling, sleep and permission services,
and the root app integration. A successful `start` confirms the pipe handshake.
Service readiness comes from the separate admin check.

## Bundled Sunshine administration

`Aurora::HostAdmin` uses Qt Network to access the authenticated loopback
endpoints defined in `AuroraHostContract.h`.

### Interface

Add this directory with `add_subdirectory`, link `Aurora::HostAdmin`, and include
`HostAdminClient.h`. The client is `Aurora::Host::HostAdminClient`.

- `open(profileDirectory, launchPassword, error)` takes the bundled host's existing
  `config` directory and its current 64-byte ASCII hex password. The lifecycle owner
  supplies the same password bytes it sends the child over stdin and releases the
  client when the host exits or restarts. The legacy profile is
  `Aurora/Sunshine/Bundled/config` under the user's Local Application Data directory on
  Windows or Application Data directory on macOS.
- The client reads the SHA-256 leaf pin from `credentials/cacert.pem` inside that
  profile and uses HTTP Basic authentication as `aurora-local`. The client holds the
  authorization in memory. The certificate must resolve to a local file inside the
  supplied profile.
- `readConfig(done)` fetches and returns a decoded JSON object. Call
  `saveConfig(prepare, verify, done)` to fetch the latest config, POST a prepared
  full payload, and verify a fresh readback. `prepare(current, error)` returns a
  `QJsonObject` or `std::nullopt` with an error. `verify(actual)` returns an empty
  string when the changes are confirmed. The catalog owns validation, the managed
  field gate, and the merge. With the catalog module, a caller can capture the
  result of `validateChanges` and use `mergeOptions` and `verifyOptions` in those
  callbacks. For preferences, the caller also owns the required privacy snapshots.
- Both methods return `true` when started and deliver one asynchronous completion
  while the client lives. `Result` contains an error code, HTTP status when available,
  an error message or the successful config. Calls belong on the client's event-loop
  thread. One operation can be in flight per client. Destruction cancels outstanding
  work. An error after POST can occur after the server applied the payload.

Each exchange has a five-second deadline and a 256 KiB limit on the config body.
Replies require pinned HTTPS, a success HTTP status, and a JSON object with boolean
`status: true`. Each exchange owns a fresh Qt network manager with direct
connections, manual redirects, and cookie handling and authentication reuse
disabled. Qt trust exceptions are limited to the exact pinned leaf on the fixed
endpoint.

This slice covers bundled config transport. The lifecycle owner, QML wiring,
privacy transport, restart, pairing, and standalone Sunshine administration are
separate integration work.

### Bundled pairing

- `readPendingPairings(PendingCompletion)` reads `GET /api/pin`. It returns
  a typed list from the response's `pairings` array. Each entry has a 32-digit
  hexadecimal ID and untrusted name and address text. `sourceIpv4` is present
  only for strict dotted-decimal IPv4 or a valid IPv4-mapped IPv6 address.
  `sourcePort` is present only for a JSON integer from 1 through 65535. Legacy
  rows with missing source metadata remain available to callers that support them.
- `approvePairing(SupervisorPairingApproval, ApprovalCompletion, stillCurrent)`
  sends `POST /api/pin` with the exact `pairing_id`, four ASCII digit `pin`, and
  `name`. Construct the approval with `SupervisorPairingApproval::authorized`
  after the coordinator has approved that match. The optional `stillCurrent`
  predicate runs on the admin thread at admission and during TLS before HTTP data
  is sent. Approval requires an authenticated HTTP success with boolean
  `status: true`.

Both calls share the settings transport's loopback endpoint, leaf pin, credentials,
deadline, and body limit. The coordinator owns supervisor authorization, whois,
source-port attribution, and correlation with the selected pending request.

## Offline verification

Run the configuration, process, administration and lifecycle tests together from the repository root.

```sh
cmake -S desktop/app/src/host -B build/sunshine-lifecycle -DCMAKE_PREFIX_PATH=/path/to/qt
cmake --build build/sunshine-lifecycle --config Release
ctest --test-dir build/sunshine-lifecycle -C Release --output-on-failure
```

On Windows, include the Qt kit's `bin` directory on `PATH` for CTest. The suite
uses temporary profiles, injected process and admin adapters, ephemeral loopback
listeners, and the admin slice's synthetic TLS identities. Tests cover port
conflicts, pinned authentication, retry and deadlines, worker responsiveness,
stale callbacks, restart suppression, and ownership after failed cleanup.

The configuration test reads `tests/legacy-inputs.json`. The PEM files in `tests/tls` are disposable loopback fixtures.
