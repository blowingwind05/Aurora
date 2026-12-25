// SPDX-License-Identifier: GPL-3.0-only
#pragma once

namespace Aurora {

enum class UnlockInputMode { Generic, Direct, WindowsFallback };

namespace StreamSession {

constexpr int AuthorizationExpired = 45;
constexpr int TransportLost = 76;
constexpr int RouteSwitched = 77;
constexpr char LaunchAccepted[] = "aurora-playback/1,launch";
constexpr char PlaybackReady[] = "aurora-playback/1,ready";
constexpr char PlaybackEnding[] = "aurora-playback/1,ending";
constexpr char PinnedControlAvailable[] = "aurora-playback/1,pinned-control";
constexpr char SwitchReady[] = "aurora-playback/1,switch-ready";
constexpr char SwitchDenied[] = "aurora-playback/1,switch-denied";
constexpr char SwitchRequest[] = "aurora-route-switch/1,stop\n";
constexpr char Reconfigure[] = "aurora-stream-reconfigure/1\t";
constexpr char ReconfigureDenied[] = "aurora-route-switch/1,deny\n";
static_assert(sizeof(ReconfigureDenied) == sizeof(SwitchRequest));
inline constexpr char SystemKeys[] = "aurora-system-keys/1 ";
inline constexpr char CompanionUiReady[] = "aurora-companion/1,ready";
inline constexpr char CompanionUiState[] = "aurora-companion/1,state ";
inline constexpr char EnableAfterPasswordSave[] = "aurora-companion/1,enable-after-save";
inline constexpr char ManageUnlockPassword[] = "aurora-companion/1,manage";
inline constexpr char PlaybackActivated[] = "aurora-companion/1,activated";
inline constexpr char UnlockInputPrefix[] = "aurora-unlock/1 ";
inline constexpr char UnlockDirectInputPrefix[] = "aurora-unlock/1,direct ";
inline constexpr char UnlockWindowsInputPrefix[] = "aurora-unlock/1,win ";
inline constexpr char UnlockWakeCommand[] = "aurora-unlock/1,wake";
inline constexpr char UnlockWakeDelivered[] = "aurora-unlock/1,wake-delivered";
inline constexpr char UnlockWakeRejected[] = "aurora-unlock/1,wake-rejected";
inline constexpr char UnlockInputDelivered[] = "aurora-unlock/1,delivered";
inline constexpr char UnlockInputRejected[] = "aurora-unlock/1,rejected";
inline constexpr int UnlockInputLimit = 512;
constexpr char SwitchChannel[] = "AURORA_STREAM_ROUTE_SWITCH";
constexpr char SasAllowed[] = "AURORA_STREAM_SAS_ALLOWED";
constexpr char DisplayChannel[] = "AURORA_STREAM_DISPLAY_CONTROL";
constexpr char StderrCapture[] = "AURORA_STREAM_CAPTURE_STDERR";
constexpr int DisplaySnapshotMaxBytes = 32 * 1024;
constexpr char DisplayPause[] = "aurora-display/1,pause\n";
constexpr char DisplayPaused[] = "aurora-display/1,paused";
constexpr char DisplayPauseDenied[] = "aurora-display/1,pause-denied";
constexpr char DisplayPresent[] = "aurora-display/1,present,";
constexpr char DisplayRelease[] = "aurora-display/1,release\n";
constexpr char DisplayReleased[] = "aurora-display/1,released";
constexpr char DisplayReleaseDenied[] = "aurora-display/1,release-denied";
constexpr char VideoFormatPrepare[] = "aurora-video-format-prepare,";
constexpr char VideoCadence[] = "aurora-video-cadence,";
constexpr char VideoFormatsAvailable[] = "aurora-video-formats/1,";
constexpr char VideoChromaAvailable[] = "aurora-video-chroma/1,available";
constexpr char VideoFormatPrepared[] = "aurora-video-format-prepared";
constexpr char VideoFormatPrepareDenied[] = "aurora-video-format-prepare-denied";
constexpr char PairedControlAvailable[] = "aurora-control/1,ready";
constexpr char ControlSummary[] = "aurora-control/1,summary\t";
constexpr char PairedControlRequest[] = "aurora-control/1,request\t";
constexpr char PairedControlResponse[] = "aurora-control/1,result\t";
constexpr int PairedControlRequestLimit = 512;
constexpr int PairedControlOutputLimit = DisplaySnapshotMaxBytes + 2;
constexpr int PairedControlResponseLimit = ((PairedControlOutputLimit + 2) / 3) * 4 + 96;
constexpr int PairedControlMaxInFlight = 5;

} // namespace StreamSession
} // namespace Aurora
