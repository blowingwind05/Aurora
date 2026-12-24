# Native stream session

Link `aurora_native_session` from `add_subdirectory(src/session)`. Include
`src/session/control` after the stream, server-info, and Tailscale targets
so the session target can link `Aurora::StreamControl`.
`SessionSupervisor` embeds the bundled worker on Windows and launches the
bundled native Moonlight window on macOS.

## Coordinator integration

1. Construct an `Aurora::Session::SessionSupervisor` on the GUI thread
   with the bundled executable and, for embedded Tailnet routes, the
   existing `EmbeddedStatusClient`. Submit a `SessionCandidate` with the
   coordinator's generation, display name, and selected host ID. Pass a
   `DirectRoute` for a direct IP and port or an `EmbeddedRoute` with the
   verified peer ID and address. `prepare()` returns the attempt token.
2. Wait for `prepared(PreparedSession)`. This indicates local runtime
   compatibility and provides the exact executable and endpoint the
   supervisor will use. On an embedded Tailnet route, that endpoint is
   the supervisor-owned loopback lease. Confirm the current account,
   device identity, access, and existing Moonlight pairing for that
   prepared route through the coordinator's existing checks. Those
   checks can use the prepared endpoint while this attempt is active.
3. After the checks pass, call `start({prepared.attempt, prepared.generation}, view)`.
   The coordinator supplies the grant only for the prepared session it
   approved. The supervisor accepts it once. Cancel the attempt if the
   checks fail, the context changes, or the user abandons it. Relay loss
   also stops the attempt. A cancel during allocation uses
   `EmbeddedStatusClient::cancelOpen()` and lets the transport drain the reply.
4. On Windows, pass the top-level stream `QWindow` and logical viewport
   in `SessionView`. Use `setViewport(rect, suppressed)` for layout and
   panel visibility. Bind the existing chrome to `videoReady`, `fullScreen`,
   `connectionMetrics` and `networkPoor`. Route full-screen changes to
   `setFullScreen()` and Cancel and Disconnect to `requestStop()`. The
   worker's full-screen event toggles the same owner and restores its
   previous normal or maximized state afterward.
5. On macOS, call `openMacWindow` before probing. AuroraStream owns the SDL
   window throughout route selection, verification, and playback. Progress
   arrives on stdin until the authorized launch record. The same process
   then uses stdin for session controls. `Phase::Standalone` means the
   launch was accepted, while video readiness requires a presented frame.
   Pass `launchOptions` and `sessionPreferences` from the same snapshot
   in `SessionView`. Handle `preferenceChangeRequested` in the
   preference layer, which validates values and persists them.

Stop keeps the relay leased until the worker exits. Windows signals the
named stop event, including when the owner receives a close request.
macOS requests termination from the standalone process. The supervisor
reaps an unresponsive worker after the six-second grace period. The
terminal `finished` signal carries the attempt, generation, reason, and
any worker exit code. It follows worker exit and submission of lease
cleanup. The tailnet client acknowledges that cleanup asynchronously.
Coordinator code owns window disposal, access policy, and any retry.

## Windows privacy screen

For a Windows session, the coordinator can attach a `SessionPrivacyRoute`
to the optional third field of `SessionAuthorization`. Capture the selected
`Discovery::StreamHost` and the successful `ServerInfo::CheckResult` for the
prepared attempt, including the last successful encoder-wait check if one
was required. Use the same route check whose request and attempt were
matched before the existing Moonlight trust check. Set `checkedRelay` to
the exact loopback endpoint passed into that check for an embedded route.
Direct routes leave it empty.

Pass the privacy route with `start({prepared.attempt, prepared.generation,
privacy}, view)`. The supervisor checks the selected host, checked endpoint,
provider, fresh privacy capability, and active worker endpoint before enabling
privacy. An omitted or mismatched grant leaves playback available. The
supervisor obtains the runtime and any relay lease from the active attempt.
Continue using `cancel(attempt)` when the caller's account or access changes.

`NativeSessionWindow.qml` binds `privacyScreen` and `privacyScreenMessage` to
the existing chrome. The supervisor checks status when video becomes ready.
Opening the control center refreshes status, and the toggle calls
`setPrivacyMode(QString)`. The displayed mode is the worker's last confirmed
state. One status or change request runs at a time. Session stop, relay loss,
or worker exit revokes privacy and reaps the control child before the session
finishes and closes its relay. The macOS standalone Moonlight window owns
its existing privacy controls.

## Windows surface helper

The supervisor uses the existing `StreamSurface` API. The lower-level
integration remains available to callers that manage their own worker:

1. On the GUI thread, create an `Aurora::Session::StreamSurface` for the
   top-level session `QWindow`. Call `prepare(owner, viewport)` before
   launching the worker. The viewport is in the owner's client coordinates
   and uses Qt logical pixels. An empty invitation indicates that the
   native surface could not be prepared.
2. Bind the actual launcher `QProcess` with `bindWorker(&child)` before
   starting it. Pass the invitation as the launcher's `embeddedInvitation`
   and request connection details. The worker receives the existing
   `AURORA_EMBEDDED_SESSION` value. Keep the existing
   `AURORA_QT_SESSION=1` selection for its optional Qt connecting stage.
3. Feed complete stdout lines from that process to
   `handleWorkerLine(&child, line)`. The existing
   `aurora-connection-stage/1,qt` line selects the connecting child after
   the helper verifies its parent and PID. Continue handling the rest of
   the child's output in the coordinator. Bind `videoReady` to
   `StreamSessionChrome.Connected` and `attachmentFailed` to
   `StreamSessionChrome.Failed`. Exit code 74 before validated video
   readiness reports attachment failure.
4. Call `setViewport(rect, suppressed)` from the chrome's layout and
   overlay bindings. Observe `clientPixelSizeChanged` for the actual
   Win32 client size. The existing worker reads that size and resizes its
   own child. Run the window's fullscreen toggle when the helper emits
   `fullscreenRequested`.
5. Route the chrome's cancel/disconnect actions and the owner's close
   handling through `requestStop()`. Keep the owner and worker alive
   through the existing graceful stop window of six seconds. The
   coordinator owns the force-stop fallback, process lifetime and the
   decision to close or keep the session chrome after `workerFinished`.
   On native handle loss the helper signals stop and revokes the
   invitation. Each subsequent `prepare` creates a new session ID.

## Worker contract

The invitation is the decimal `HWND:PID:32-lowercase-hex-id`. Its HWND is
a real native child of the identified local owner. The helper uses the
existing `Aurora.Embedded.<id>` window property with value `1` and the
`Local\\Aurora.Embedded.<id>` named events. `.ready` and `.stop` are
manual-reset, and `.fullscreen` is auto-reset. The helper rejects existing
event objects instead of reusing them.

The worker already checks the parent PID, child style and window property
before opening the events. The helper pins the bound worker's process
handle and accepts video readiness only if a visible, direct renderer
child belongs to that worker. The parent checks the host HWND, property
and owner throughout the session.

## Same-window gateway and texture evidence

The current Windows Moonlight patch creates the
`AuroraEmbeddedStreamSurface` child HWND and passes it to
`SDL_CreateWindowFrom`. The Qt connection-stage patch attaches a separate
`QQuickView` to the same parent HWND. These hooks expose window handles,
named events and text status. There is no shared graphics resource or
frame transfer in that IPC for Qt Quick to import as a texture.

In the fixture, the existing `StreamSessionChrome.qml` stays in a
separate client-area band above the video. In fullscreen the fixture
reserves a two-pixel pointer strip when the controls are hidden and
expands the band when they appear. Opening an inline QML panel temporarily
hides the native video child so the panel remains visible and interactive.
The existing child HWND stays attached and returns when the panel closes.
A live overlay over the HWND would need a separate native popup or a
shared-frame contract.

## Stream process client

The desktop launches and monitors the player. The [AuroraStream entry point](../../../runtime/stream/AuroraStreamMain.cpp)
dispatches requests inside the child process.

Use `include(src/session/Stream.cmake)` and link `aurora_native_stream`. The
target uses C++17 and Qt 5.15 or Qt 6 Core and Network. Its route type uses
`QHostAddress` for numeric formatting and validation.

### Build the command

1. Call `Aurora::Stream::findStreamRuntime(QCoreApplication::applicationDirPath())`.
   An empty result means the runtime is missing. The search retains the current
   Windows `Components/Stream` layout, legacy integrated and separate
   directories, and the installed Moonlight fallback. The native Windows shell
   can pass its own directory from inside `Components/Stream`. On macOS,
   the integrated runtime is the `AuroraStream` executable in `Contents/MacOS`,
   with its existing sibling `Frameworks`, `PlugIns`, and `Resources` layout.
   A standalone Moonlight app remains a fallback. The working directory is
   the selected executable's directory for every command.
2. Fill a `Request` with an `Operation` and the endpoint selected by the
   coordinator. The coordinator owns access approval, host identity and
   certificate trust, pairing exchanges, and relay leases. For embedded
   Tailnet, pass the leased `127.0.0.1` endpoint with its base port, the
   selected host ID and `viaEmbeddedTailnet = true`. Retain the lease until
   the child finishes. Direct routes use numeric IPv4 or unscoped IPv6.
3. Call `makeCommand(program, request)` and handle the returned
   `CommandError` if there is no command. For playback, supply the validated
   `launchOptions` and `sessionPreferences` snapshots. The bundled worker
   reads `AURORA_STREAM_OPTIONS` and translates launch values inside AuroraStream.
   Only the standalone fallback needs engine flags on the command line.
   For a Windows embedded session, supply the coordinator's existing
   `HWND:PID:session-id` invitation and request connection details.
4. For capability checks, use `makeProbeCommand(program, probe)` and
   `probeSucceeded(probe, exitCode, stdout)`. The three version probes are
   standalone options. The background-pair probe sends the existing
   background help command. Embedded-window support is a Windows probe.

The builder passes fields as individual arguments. The bundled runtime gets
`--aurora-runtime` before commands, including background pairing, list,
wallpaper, power, and privacy. Standalone Moonlight gets its upstream
playback, pairing, and list arguments. For wallpaper, an empty
`wallpaperRevision` represents the existing `-` argument. The builder
replaces any inherited session invitation, connection-details, macOS
session-control and relay fields with the data for this launch.

### Own the child

Create one `StreamProcess` per launch on the coordinator's Qt event-loop
thread. Connect the inherited `QProcess` signals before calling
`launch(*result.command, &error)`. A successful submission can still emit
`errorOccurred(QProcess::FailedToStart)`. For capture commands, consume
`readyReadStandardOutput` and read the final bytes at `finished`.
Stdout carries the existing protocol and exit codes pass through QProcess.
Forwarded commands retain the parent's standard channels.

Set command deadlines in the coordinator and call `cancel()` on timeout
or cancellation. A Windows embedded session can first signal its existing
stop event and use `cancel()` after the grace period. Keep the process
owner alive until completion. Destruction cleans up a running child. On
Windows 10 and later, a kill-on-close job binds the child at creation and
also handles abrupt parent exit.

## Offline verification

Configure `cmake -S desktop/app/src/session/tests -B <build-dir>`,
build with the shell's Qt toolchain and run CTest. The supervisor fixture
uses the repository's stream entry gate and fake Moonlight and tailnet
children. It covers the authorization gate, viewport and full-screen
handling, relay lifetime, cancellation during allocation, and graceful
and forced worker stops. On Windows it also checks confirmed privacy state,
route mismatches, suppression of overlapping requests, and control-worker
reaping on stop, relay loss, and playback exit. The Windows surface fixture
loads the existing stream chrome in a `QQuickView` and exercises the original
invitation, window validation and events. Both fixtures use local child
processes and pipes.

The launcher and identity tests use AuroraFakeMoonlight to verify process arguments, the child environment and identity handling.
