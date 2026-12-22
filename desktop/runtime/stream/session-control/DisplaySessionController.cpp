// SPDX-License-Identifier: GPL-3.0-only
#include "DisplaySessionController.h"
#include "SessionControlText.h"

#include "../AuroraStreamSessionProtocol.h"

#include <QDebug>
#include <algorithm>
#include <utility>

namespace Aurora::SessionControl {
namespace Control = Stream::Control;
namespace {

constexpr int displayPollMs = AURORA_DISPLAY_POLL_MS;
constexpr int topologyPollMs = AURORA_INVENTORY_POLL_MS;
constexpr int barrierTimeoutMs = 2200;
// Check just after DisplaySwitch's 18-second deadline.
constexpr int switchTimeoutMs = 18050;

} // namespace

DisplaySessionController::DisplaySessionController(SessionControlTransport &transport,
                                                   std::function<bool()> privacyAllowsChanges,
                                                   std::function<bool()> /* legacy restore callback */)
    : transport_(transport), privacyAllowsChanges_(std::move(privacyAllowsChanges))
{
    displayMessageTimer_.setSingleShot(true);
    displayMessageTimer_.setTimerType(Qt::PreciseTimer);
    displayMessageTimer_.setInterval(4500);
    connect(&displayMessageTimer_, &QTimer::timeout, this, [this] {
        displayMessage_.clear();
        emit changed();
    });
    privacyDisplayPoll_.setSingleShot(true);
    connect(&privacyDisplayPoll_, &QTimer::timeout, this, &DisplaySessionController::refreshPrivacyDisplay);
    discoveryPoll_.setSingleShot(true);
    connect(&discoveryPoll_, &QTimer::timeout, this, [this] {
        if (unsupportedInventorySeen_)
            refresh();
        else
            discover();
    });
    topologyPoll_.setSingleShot(true);
    connect(&topologyPoll_, &QTimer::timeout, this, [this] {
        if (displayRequest_.isNull() && !displaySwitch_.active() && !privacyDisplayPoll_.isActive())
            refresh();
        else if (transport_.context().streaming)
            topologyPoll_.start(topologyPollMs);
    });
}

void DisplaySessionController::setDisplayMessage(const QString &message, bool inProgress)
{
    displayMessageTimer_.stop();
    displayMessage_ = message;
    if (!message.isEmpty() && !inProgress) {
        qWarning() << "Session display control:" << message;
        displayMessageTimer_.start();
    }
}

bool DisplaySessionController::needsService() const
{
    return busy() || privacyDisplayPoll_.isActive() || discoveryPoll_.isActive() ||
        topologyPoll_.isActive() || displayMessageTimer_.isActive();
}

void DisplaySessionController::discover()
{
    const auto context = transport_.context();
    if (!context.streaming || !context.displayAvailable || !context.controlsAvailable || context.finishing)
        return;
    topologyPoll_.start(topologyPollMs);
    if (!displaySnapshot_.isEmpty() || discoveryPoll_.isActive() || discoveryAttempts_ == 4)
        return;
    if (!displaySwitch_.active() && startDisplayOperation(QStringLiteral("list"), {}, true))
        ++discoveryAttempts_;
}

void DisplaySessionController::refresh()
{
    const auto context = transport_.context();
    if (!context.streaming || !context.displayAvailable || !context.controlsAvailable || context.finishing)
        return;
    topologyPoll_.start(topologyPollMs);
    if (!displaySwitch_.active())
        startDisplayOperation(QStringLiteral("list"), {}, true);
}

bool DisplaySessionController::blocksPlaybackReplacement() const
{
    return releaseBlocked_ || displaySwitch_.active() || (!displayRequest_.isNull() && displayOperation_ != QLatin1String("list"));
}

void DisplaySessionController::setVideoFormats(quint32 formats, quint32 hardware)
{
    formats &= AURORA_VF_ALL;
    hardware &= formats;
    if (localVideoFormats_ == formats && hardwareVideoFormats_ == hardware) return;
    hardwareVideoFormats_ = hardware;
    localVideoFormats_ = formats;
    emit changed();
}

quint32 DisplaySessionController::availableVideoFormats() const
{
    if (presentedFormat_ && presentedFormat_ != displaySnapshot_.value("videoFormat").toUInt())
        return 0;
    return localVideoFormats_ & displaySnapshot_.value("videoFormats").toUInt();
}

QVariantMap DisplaySessionController::state() const
{
    auto state = displaySnapshot_;
    state.insert(QStringLiteral("busy"), (!displayRequest_.isNull() && !silentList_) || displaySwitch_.active());
    state.insert(QStringLiteral("cadenceOnly"), cadenceOnly_);
    state.insert(QStringLiteral("switchTarget"), cadenceOnly_ ? queuedSelection_ : displaySwitch_.target());
    state.insert(QStringLiteral("creating"), displayOperation_ == QLatin1String("create"));
    state.insert(QStringLiteral("message"), displayMessage_);
    if (releaseBlocked_ || !privacyAllowsChanges_()) {
        state.insert(QStringLiteral("canCreate"), false);
        state.insert(QStringLiteral("canSelect"), false);
        state.insert(QStringLiteral("canConfigure"), false);
        auto displays = state.value(QStringLiteral("displays")).toList();
        for (auto &entry : displays) {
            auto display = entry.toMap();
            display.insert(QStringLiteral("removable"), false);
            entry = std::move(display);
        }
        state.insert(QStringLiteral("displays"), displays);
    }
    return state;
}

std::optional<DisplaySessionController::VideoFormatChange> DisplaySessionController::planVideoFormat(
    QVariantMap current, QVariantMap requested, const QSize &reportedVideoSize, const QString &option) const
{
    if (releaseBlocked_ || !privacyAllowsChanges_() || !displaySnapshot_.value(QStringLiteral("canConfigure")).toBool())
        return {};
    if (option == "hdr" || (option == "chroma" && displaySnapshot_.contains("videoFormats"))) {
        const auto actual = displaySnapshot_.value("videoFormat").toUInt();
        const auto available = availableVideoFormats();
        auto format = AuroraDisplayControls::videoFormat(displaySnapshot_);
        if (!actual || !available || !format.valid() || displaySnapshot_.contains("pendingDisplayId") ||
            displaySnapshot_.value("switchUnconfirmed").toBool() || displaySnapshot_.value("status") != "ok")
            return {};
        const auto hdr = requested.take("hdr").toString();
        const auto chroma = requested.take("chroma").toString();
        current.remove("hdr");
        current.remove("chroma");
        if (current != requested || (hdr != "on" && hdr != "off" && !(hdr.isEmpty() && option == "chroma")) ||
            (chroma != "420" && chroma != "444" && !(chroma.isEmpty() && option == "hdr")))
            return {};
        format.hdrLast = option == "hdr";
        format.format = AuroraDisplayControls::pickFormat(available, actual,
            hdr.isEmpty() ? aurora_video_format_hdr(actual) : hdr == "on",
            chroma.isEmpty() ? aurora_video_format_chroma(actual) : chroma.toInt(), option == "hdr", hardwareVideoFormats_);
        if (!format.format) return {};
        format.chroma = aurora_video_format_chroma(format.format);
        return VideoFormatChange{displaySnapshot_.value("activeDisplayId").toString(), format, actual == format.format};
    }
    if (option == "chroma") {
        const auto value = requested.take("chroma").toString();
        current.remove("chroma");
        auto format = AuroraDisplayControls::videoFormat(displaySnapshot_);
        const int actual = displaySnapshot_.value("videoChroma").toInt();
        if (current != requested || (value != "420" && value != "444") || !format.valid() || !actual ||
            !displaySnapshot_.value("canConfigureChroma").toBool() ||
            displaySnapshot_.contains("pendingDisplayId") || displaySnapshot_.value("status") != "ok")
            return {};
        format.chroma = value.toInt();
        return VideoFormatChange{displaySnapshot_.value("activeDisplayId").toString(), format, actual == format.chroma};
    }
    const auto previousResolution = current.take(QStringLiteral("resolution")).toString();
    const auto resolution = requested.take(QStringLiteral("resolution")).toString();
    const int previousFps = current.take(QStringLiteral("fps")).toInt();
    const int fps = requested.take(QStringLiteral("fps")).toInt();
    const bool changesSize = resolution != previousResolution;
    if (current != requested || (!changesSize && fps == previousFps))
        return {};

    auto active = AuroraDisplayControls::videoFormat(displaySnapshot_);
    if (!active.width && !reportedVideoSize.isEmpty()) {
        active.width = reportedVideoSize.width();
        active.height = reportedVideoSize.height();
    }
    const int targetFps = fps != previousFps || active.fps == 0 ? fps : active.fps;
    const auto format = changesSize
        ? AuroraDisplayControls::requestedVideoFormat(resolution, targetFps,
              AuroraDisplayControls::activeDisplayVideoFormat(displaySnapshot_, targetFps))
        : AuroraDisplayControls::VideoFormat{active.width, active.height, targetFps};
    if (!format.valid())
        return {};
    return VideoFormatChange{displaySnapshot_.value(QStringLiteral("activeDisplayId")).toString(),
                             format, active.valid() && format == active};
}

bool DisplaySessionController::requestDisplay(const QString &operation, const QString &id)
{
    const bool reading = operation == QLatin1String("list");
    const bool creating = operation == QLatin1String("create");
    const bool selecting = operation == QLatin1String("select");
    const auto context = transport_.context();
    const bool superseding = selecting && cadenceOnly_;
    if (!context.displayAvailable || !context.controlsAvailable ||
        (!superseding && (!displayRequest_.isNull() || displaySwitch_.active())) ||
        (!reading && (releaseBlocked_ || !privacyAllowsChanges_()))) {
        if (!reading && displayRequest_.isNull()) {
            setDisplayMessage(SessionControlText::tr("当前无法更改显示器，请等待会话操作完成。"));
            emit changed();
        }
        return false;
    }

    if (selecting || operation == QLatin1String("remove")) {
        if (selecting && !displaySnapshot_.value(QStringLiteral("canSelect")).toBool())
            return false;
        const auto target = id.toUInt();
        const auto displays = displaySnapshot_.value(QStringLiteral("displays")).toList();
        const auto display = std::find_if(displays.cbegin(), displays.cend(), [&](const QVariant &value) {
            return value.toMap().value(QStringLiteral("id")).toString() == id;
        });
        if (!target || id != QString::number(target) || display == displays.cend() ||
            !display->toMap().value(selecting ? QStringLiteral("selectable") : QStringLiteral("removable")).toBool())
            return false;
    } else if ((!reading && !creating) || (creating && !displaySnapshot_.value(QStringLiteral("canCreate")).toBool())) {
        return false;
    }

    if (selecting) {
        if (id == displaySnapshot_.value(QStringLiteral("activeDisplayId")).toString())
            return false;
        if (superseding) {
            // The Mac transport owns the channel until its reply arrives. Skip
            // further polling and keep playback live until that slot is free.
            if (!displayRequest_.isNull()) {
                queuedSelection_ = id;
                emit changed();
                return true;
            }
            fpsAfterSelection_ = displaySwitch_.format().fps;
            ++displaySwitchSequence_;
            cadenceOnly_ = false;
            displaySwitch_.clear();
        }
        if (!beginDisplaySwitch(id)) {
            if (std::exchange(fpsAfterSelection_, 0))
                emit formatChangeFinished(false, false, SessionControlText::tr("切屏未完成，已保留原帧率。"));
            setDisplayMessage(SessionControlText::tr("当前串流无法切换显示器。"));
            emit changed();
            return false;
        }
        emit changed();
        return true;
    }
    if (startDisplayOperation(operation, id))
        return true;
    if (!reading) {
        setDisplayMessage(SessionControlText::tr("暂时无法更改显示器。"));
        emit changed();
    }
    return false;
}

bool DisplaySessionController::beginDisplaySwitch(const QString &id, AuroraDisplayControls::VideoFormat format)
{
    const auto context = transport_.context();
    const auto target = id.toUInt();
    if (releaseBlocked_ || !context.displayAvailable || !context.controlsAvailable || !privacyAllowsChanges_() ||
        !target || id != QString::number(target) ||
        ((format.width || format.height || format.fps || format.chroma || format.format) && !format.valid()) ||
        displaySwitch_.active())
        return false;
    if (!displayRequest_.isNull()) {
        if (!silentList_ || !format.valid() || discardPrivacyInventory_) return false;
        // Let the background list finish, then use its updated capabilities.
        displaySwitch_.begin(id, format);
        waitingForInventory_ = true;
        ++displaySwitchSequence_;
        return true;
    }
    const auto active = AuroraDisplayControls::videoFormat(displaySnapshot_);
    previousFormat_ = active;
    nextCandidate_.reset();
    retryAfterRelease_ = releaseRetried_ = false;
    if (format.format) {
        const auto actual = displaySnapshot_.value("videoFormat").toUInt();
        if (!actual || actual == format.format || !(availableVideoFormats() & format.format) ||
            !displaySnapshot_.value("canConfigure").toBool() || displaySnapshot_.value("status") != "ok" ||
            displaySnapshot_.contains("pendingDisplayId") || displaySnapshot_.value("switchUnconfirmed").toBool() ||
            displaySnapshot_.value("activeDisplayId").toString() != id ||
            format.width != active.width || format.height != active.height || format.fps != active.fps)
            return false;
        format.chroma = aurora_video_format_chroma(format.format);
        previousFormat_.format = actual;
        previousFormat_.chroma = aurora_video_format_chroma(actual);
    } else if (format.chroma) {
        const auto plan = planVideoFormat({}, {{"chroma", QString::number(format.chroma)}}, {}, "chroma");
        if (!plan || plan->displayId != id || !(plan->format == format) || plan->alreadyCurrent)
            return false;
        previousFormat_.chroma = displaySnapshot_.value("videoChroma").toInt();
    }
    restoringFormat_ = false;
    submittedFormat_ = false;
    supersededGeneration_ = 0;
    const bool cadence = !format.chroma && format.valid() && active.valid() && aurora_cadence_available(
        displaySnapshot_.value("canSetFps").toBool(), displaySnapshot_.value("activeDisplayId").toUInt(),
        target, active.width, active.height, format.width, format.height);
    // An explicit current VF makes resizes reversible on a format-aware host.
    // Cadence-only requests still bypass the decoder and pointer barriers.
    const auto current = displaySnapshot_.value("videoFormat").toUInt();
    if (!cadence && !format.chroma && format.valid() && active.valid() &&
        (current & availableVideoFormats()) && !(format == active)) {
        format.format = previousFormat_.format = current;
        format.chroma = previousFormat_.chroma = aurora_video_format_chroma(current);
    }
    if (!cadence && !transport_.sendDisplayCommand(StreamSession::DisplayPause))
        return false;
    displaySwitch_.begin(id, format, format.valid() && active.valid() &&
                         (active.width != format.width || active.height != format.height));
    cadenceOnly_ = cadence;
    setDisplayMessage({});
    const auto sequence = ++displaySwitchSequence_;
    if (cadence) {
        // No viewport change. Never freeze the pointer or pause the decoder.
        if (!startDisplayOperation(QStringLiteral("cadence"), id)) {
            cadenceOnly_ = false;
            displaySwitch_.clear();
            return false;
        }
        QTimer::singleShot(5000, this, [this, sequence] {
            // A superseded request now uses the transport's own timeout.
            if (displaySwitchSequence_ != sequence || !cadenceOnly_ || !queuedSelection_.isEmpty()) return;
            if (!displayRequest_.isNull()) {
                transport_.cancelRequest(Channel::Display, displayRequest_);
                clearRequest();
            }
            finishDisplaySwitch(SessionControlText::tr("未收到帧率确认，串流继续。"));
        });
        return true;
    }
    displayPausePending_ = true;
    QTimer::singleShot(barrierTimeoutMs, this, [this, sequence] {
        if (displaySwitchSequence_ == sequence && displayPausePending_)
            finishDisplaySwitch(SessionControlText::tr("主控播放进程未能确认暂停鼠标。"), true);
    });
    armSwitchTimeout();
    return true;
}

void DisplaySessionController::armSwitchTimeout()
{
    const auto sequence = displaySwitchSequence_;
    const auto format = displaySwitch_.format();
    QTimer::singleShot(switchTimeoutMs, Qt::PreciseTimer, this, [this, sequence, format] {
        if (displaySwitchSequence_ == sequence && displaySwitch_.active() && !releasePending_ && displaySwitch_.expired())
            finishDisplaySwitch(format.valid() ? SessionControlText::tr("未能确认画面设置。") :
                SessionControlText::tr("切换显示器超时，串流已结束。"), true);
    });
}

void DisplaySessionController::beginPausedDisplaySwitch(bool paused)
{
    if (!displayPausePending_ || !displaySwitch_.active())
        return;
    displayPausePending_ = false;
    const auto format = displaySwitch_.format();
    if (!paused)
        return settleDisplaySwitch(SessionControlText::tr("播放组件暂时无法切换画面。"), false, false, false);
    if (format.valid()) {
        const auto parameters = format.arguments().join(QLatin1Char(',')).toLatin1();
        if (!transport_.sendDisplayCommand(QByteArray(StreamSession::VideoFormatPrepare) + parameters + '\n'))
            return finishDisplaySwitch(SessionControlText::tr("当前播放组件无法热切换画面。"), false, false, true);
        formatPreparationPending_ = true;
        const auto sequence = displaySwitchSequence_;
        QTimer::singleShot(barrierTimeoutMs, this, [this, sequence] {
            if (displaySwitchSequence_ == sequence && formatPreparationPending_)
                finishDisplaySwitch(SessionControlText::tr("播放组件未确认画面准备。"), false, false, true);
        });
        return;
    }
    if (!startDisplayOperation(QStringLiteral("select"), displaySwitch_.target()))
        finishDisplaySwitch(SessionControlText::tr("当前串流无法切换显示器。"));
}

std::optional<AuroraDisplayControls::VideoFormat> DisplaySessionController::nextCandidate() const
{
    auto target = displaySwitch_.format();
    if (restoringFormat_ || !target.format || target.format == previousFormat_.format ||
        !privacyAllowsChanges_() || !transport_.context().controlsAvailable)
        return {};
    target.rejected |= target.format;
    const auto candidates = localVideoFormats_ & displaySnapshot_.value("videoFormats").toUInt() &
        ~target.rejected & ~previousFormat_.format;
    const auto next = AuroraDisplayControls::pickFormat(candidates, previousFormat_.format,
        aurora_video_format_hdr(target.format), target.chroma, target.hdrLast, hardwareVideoFormats_);
    if (!next) return {};
    target.format = next;
    target.chroma = aurora_video_format_chroma(next);
    return target;
}

void DisplaySessionController::beginPreparedVideoFormat(bool prepared)
{
    if (!formatPreparationPending_ || !displaySwitch_.active())
        return;
    formatPreparationPending_ = false;
    if (!prepared) {
        // Explicit decoder rejection: no configure has been sent. The input
        // barrier remains closed and each candidate can be tried only once.
        if (const auto next = nextCandidate()) {
            ++displaySwitchSequence_;
            displaySwitch_.begin(displaySwitch_.target(), *next);
            armSwitchTimeout();
            displayPausePending_ = true;
            return beginPausedDisplaySwitch(true);
        }
        return finishDisplaySwitch(SessionControlText::tr("当前播放组件无法热切换画面。"), false, false, true);
    }
    if (!startDisplayOperation(QStringLiteral("configure"), displaySwitch_.target()))
        finishDisplaySwitch(SessionControlText::tr("无法发送画面设置，请重试。"));
}

bool DisplaySessionController::startDisplayOperation(const QString &operation, const QString &id, bool silentList)
{
    const auto context = transport_.context();
    if (!displayRequest_.isNull() || !context.displayAvailable || !context.controlsAvailable)
        return false;
    const auto token = QUuid::createUuid();
    const auto format = (operation == QLatin1String("configure") || operation == QLatin1String("cadence")) ? displaySwitch_.format() :
        AuroraDisplayControls::VideoFormat{};
    Request request{token, Control::Operation::DisplayControl};
    request.display = {operation, id.toUInt(),
        operation == QLatin1String("create") ? (token.data1 ? token.data1 : 1u) : 0u,
        format.width, format.height, format.fps, format.chroma, format.format};
    if (!transport_.startRequest(Channel::Display, request))
        return false;

    if (format.format) submittedFormat_ = true;
    displayRequest_ = token;
    displayOperation_ = operation;
    if (operation != "list") {
        inventoryChange_ = {};
        if (operation == "create") inventoryChange_.operation = AURORA_CREATE;
        if (operation == "remove") {
            inventoryChange_.operation = AURORA_REMOVE;
            inventoryChange_.target = id.toUInt();
        }
    }
    silentList_ = silentList;
    if (operation != QLatin1String("list")) {
        recheckingDisplays_ = false;
        setDisplayMessage({});
        emit changed();
    }
    return true;
}

void DisplaySessionController::complete(const Control::Result &result)
{
    displayRequest_ = {};
    const auto operation = std::exchange(displayOperation_, {});
    const bool silentList = std::exchange(silentList_, false);
    const bool reading = operation == QLatin1String("list");
    const auto context = transport_.context();
    if (context.finishing || !context.displayAvailable)
        return;

    if (cadenceOnly_ && !queuedSelection_.isEmpty()) {
        const auto target = std::exchange(queuedSelection_, QString());
        if (!requestDisplay("select", target) && cadenceOnly_)
            finishDisplaySwitch(SessionControlText::tr("当前串流无法切换显示器。"));
        return;
    }

    if (reading && std::exchange(discardPrivacyInventory_, false)) {
        refreshPrivacyDisplay();
        return;
    }

    auto snapshot = AuroraDisplayControls::snapshot(result.displaySnapshot);
    if (reading)
        privacyDisplayRefresh_.observe(snapshot);
    if (!snapshot.isEmpty())
        displaySnapshot_ = snapshot;
    if (reading) {
        if (snapshot.isEmpty() && (displaySnapshot_.isEmpty() || recheckingDisplays_ || !silentList))
            qWarning() << "Session display inventory unconfirmed, result:" << static_cast<int>(result.status);
        const bool missingInventory = result.status == Control::Status::CapabilityUnavailable;
        if (missingInventory && unsupportedInventorySeen_) {
            topologyPoll_.stop();
            discoveryPoll_.stop();
            privacyDisplayPoll_.stop();
            privacyDisplayRefresh_.clear();
        } else if (missingInventory && !displaySwitch_.active()) {
            discoveryPoll_.start(600);
        } else if (context.streaming && context.controlsAvailable) {
            topologyPoll_.start(topologyPollMs);
        }
        unsupportedInventorySeen_ = missingInventory;
    }
    if (privacyDisplayRefresh_.pending())
        privacyDisplayPoll_.start(displayPollMs);
    else
        privacyDisplayPoll_.stop();
    if (discoveryAttempts_ > 0 && discoveryAttempts_ < 4 && displaySnapshot_.isEmpty() &&
        result.status != Control::Status::CapabilityUnavailable)
        discoveryPoll_.start(900);
    if (displaySwitch_.active()) {
        recheckingDisplays_ = false;
        if (std::exchange(waitingForInventory_, false)) {
            const auto id = displaySwitch_.target();
            const auto format = displaySwitch_.format();
            displaySwitch_.clear();
            if (format.chroma && !snapshot.isEmpty() && snapshot.value("activeDisplayId").toString() == id &&
                snapshot.value("status") == "ok" && !snapshot.contains("pendingDisplayId") &&
                snapshot.value("videoChroma").toInt() == format.chroma &&
                (!format.format || snapshot.value("videoFormat").toUInt() == format.format)) {
                emit formatChangeFinished(true, false, {});
                emit changed();
                return;
            }
            if ((!format.chroma || !snapshot.isEmpty()) && displaySnapshot_.value("activeDisplayId").toString() == id &&
                displaySnapshot_.value("canConfigure").toBool() && beginDisplaySwitch(id, format))
                return;
            emit formatChangeFinished(false, false, SessionControlText::tr("当前显示器已变化，请重新选择画面设置。"));
            emit changed();
            return;
        }
        if (cadenceOnly_) {
            const auto status = QJsonDocument::fromJson(result.displaySnapshot).object().value("status").toString();
            const bool waiting = status == "pending" || snapshot.contains("pendingDisplayId");
            if (!waiting && status == "ok" && snapshot.value("activeDisplayId").toString() == displaySwitch_.target() &&
                AuroraDisplayControls::videoFormat(snapshot) == displaySwitch_.format()) {
                // A scheduling hint for the local frame pacer, not an input barrier.
                transport_.sendDisplayCommand(QByteArray(StreamSession::VideoCadence) +
                                              QByteArray::number(displaySwitch_.format().fps) + '\n');
                return finishDisplaySwitch({}, false, true);
            }
            if ((!waiting && !status.isEmpty() && status != "not-ready" && status != "ok") ||
                snapshot.value("failedDisplayId").toString() == displaySwitch_.target() ||
                result.status == Control::Status::CapabilityUnavailable ||
                result.status == Control::Status::InvalidAuthorization)
                return finishDisplaySwitch(SessionControlText::tr("被控端未应用所选帧率。"));
            const auto sequence = displaySwitchSequence_;
            QTimer::singleShot(displayPollMs, this, [this, sequence] {
                if (cadenceOnly_ && displaySwitchSequence_ == sequence && !startDisplayOperation(QStringLiteral("list")))
                    finishDisplaySwitch(SessionControlText::tr("未收到帧率确认，串流继续。"));
            });
            return;
        }
        const bool configuring = displaySwitch_.format().valid();
        if (!reading && snapshot.isEmpty() && !result.displaySnapshot.isEmpty()) {
            const auto status = QJsonDocument::fromJson(result.displaySnapshot).object().value(QStringLiteral("status")).toString();
            if (status == QLatin1String("busy") || status == QLatin1String("denied")) {
                refreshAfterRejection_ = true;
                return finishDisplaySwitch(SessionControlText::tr("被控端当前无法更改显示器。"));
            }
        }
        if (configuring && operation == QLatin1String("configure") &&
            result.status == Control::Status::CapabilityUnavailable)
            return finishDisplaySwitch(SessionControlText::tr("被控端不支持热切换画面。"), false, false, true);
        using Progress = AuroraDisplayControls::SwitchProgress;
        // A busy host can still report the first frame of the failed transition.
        // It cannot serve as the boundary for the decoder restoring the old sampling.
        if (supersededGeneration_ && snapshot.contains("pendingDisplayId") &&
            snapshot.value("switchGeneration").toUInt() == supersededGeneration_) {
            const auto sequence = displaySwitchSequence_;
            QTimer::singleShot(displayPollMs, this, [this, sequence] {
                if (displaySwitchSequence_ == sequence && displaySwitch_.active() && !releasePending_ &&
                    !startDisplayOperation(QStringLiteral("configure"), displaySwitch_.target()))
                    finishDisplaySwitch(SessionControlText::tr("无法重新确认原画面格式。"));
            });
            return;
        }
        const auto progress = displaySwitch_.observe(snapshot, operation == QLatin1String("configure"));
        if (progress == Progress::Applied) {
            const auto target = displaySwitch_.format().format;
            if (target && presentedFormat_ && presentedFormat_ != target)
                return finishDisplaySwitch(SessionControlText::tr("播放组件未确认目标画面格式。"));
            return finishDisplaySwitch({}, false, true);
        }
        if (progress == Progress::Unsupported && !displaySwitch_.generation() &&
            snapshot.value("status") == "mode-unavailable" && !snapshot.contains("pendingDisplayId") &&
            snapshot.value("videoFormat").toUInt() == previousFormat_.format &&
            snapshot.value("activeDisplayId").toString() == displaySwitch_.target()) {
            nextCandidate_ = nextCandidate();
            retryAfterRelease_ = nextCandidate_.has_value();
        }
        if (progress == Progress::Unsupported)
            return finishDisplaySwitch(SessionControlText::tr("被控端不支持这组实时画面设置。"), false, false, true);
        if (progress == Progress::Rejected) {
            refreshAfterRejection_ = true;
            return finishDisplaySwitch(configuring ? SessionControlText::tr("被控端未接受画面设置。") : SessionControlText::tr("被控端未能切换显示器。"));
        }
        if (progress == Progress::Uncertain)
            return finishDisplaySwitch(SessionControlText::tr("无法确认鼠标目标。"), true);
        if (progress == Progress::Present) {
            const QByteArray request = QByteArray(StreamSession::DisplayPresent) +
                QByteArray::number(displaySwitch_.generation()) + ',' + QByteArray::number(displaySwitch_.firstFrame()) + '\n';
            if (!transport_.sendDisplayCommand(request))
                return finishDisplaySwitch(SessionControlText::tr("无法确认新画面。"), true);
            displaySwitch_.presentationRequested();
        }
        const auto sequence = displaySwitchSequence_;
        QTimer::singleShot(displayPollMs, this, [this, sequence] {
            if (displaySwitchSequence_ == sequence && displaySwitch_.active() && !releasePending_)
                startDisplayOperation(QStringLiteral("list"));
        });
        emit changed();
        return;
    }
    const bool rechecking = std::exchange(recheckingDisplays_, false);
    if (rechecking && !inventoryChange_.target) inventoryChange_ = {};
    if (inventoryChange_.operation && !snapshot.isEmpty()) {
        const auto affected = snapshot.value("displayId").toUInt();
        const auto id = inventoryChange_.target ? inventoryChange_.target : affected;
        const auto status = snapshot.value("status").toString();
        if (id && (status == "ok" || status == "pending")) {
            aurora_display_update_t update{};
            update.affected = affected;
            update.settled = status == "ok" && !snapshot.contains("pendingDisplayId");
            for (const auto &item : snapshot.value("displays").toList()) {
                const auto row = item.toMap();
                if (row.value("id").toUInt() != id) continue;
                update.present = true;
                update.is_virtual = row.value("kind") == "virtual";
                update.ready = row.value("ready").toBool();
                break;
            }
            const auto step = aurora_display_advance(&inventoryChange_, update);
            if (step.busy) topologyPoll_.start(step.delay_ms);
            if (step.failed) setDisplayMessage(SessionControlText::tr("被控端未确认显示器变更。"));
            else if (!step.busy) setDisplayMessage({});
            else if (rechecking) setDisplayMessage(SessionControlText::tr("被控端未确认显示器变更。"));
            emit changed();
            return;
        }
        inventoryChange_ = {};
    }
    if (silentList && !rechecking) {
        emit changed();
        return;
    }
    if (!snapshot.isEmpty()) {
        const auto status = snapshot.value(QStringLiteral("status")).toString();
        if (operation == QLatin1String("create") && status == QLatin1String("capacity"))
            setDisplayMessage(SessionControlText::tr("当前会话已达到虚拟显示器上限。"));
        else if (operation == QLatin1String("create") && status == QLatin1String("unavailable"))
            setDisplayMessage(SessionControlText::tr("被控端当前没有可用的虚拟显示器。"));
        else if (status != QLatin1String("ok") || rechecking)
            setDisplayMessage(SessionControlText::tr("被控端未确认显示器变更。"));
        else
            setDisplayMessage({});
    } else if (operation != QLatin1String("list")) {
        qWarning() << "Session display change unconfirmed, result:" << static_cast<int>(result.status);
        recheckingDisplays_ = requestDisplay(QStringLiteral("list"));
        setDisplayMessage(recheckingDisplays_ ? SessionControlText::tr("正在重新确认显示器状态…")
                                              : SessionControlText::tr("未收到显示器变更确认。"), recheckingDisplays_);
    } else if (rechecking || !displayMessage_.isEmpty()) {
        setDisplayMessage(SessionControlText::tr("未能重新确认显示器状态。"));
    }
    emit changed();
}

void DisplaySessionController::finishDisplaySwitch(const QString &message, bool uncertain, bool applied, bool fallback)
{
    displayPausePending_ = false;
    formatPreparationPending_ = false;
    recheckingDisplays_ = false;
    auto format = displaySwitch_.format();
    if (format.chroma) {
        if (!displayRequest_.isNull()) {
            transport_.cancelRequest(Channel::Display, displayRequest_);
            clearRequest();
        }
        // Keep the input barrier while undoing a presented change. Never replace the worker.
        if (!applied && !restoringFormat_ &&
            (displaySwitch_.presentationPending() || (submittedFormat_ && (uncertain || displaySwitch_.generation()))) &&
            displaySnapshot_.value("activeDisplayId").toString() == displaySwitch_.target()) {
            nextCandidate_ = nextCandidate();
            restoringFormat_ = true;
            supersededGeneration_ = displaySwitch_.generation();
            format = previousFormat_;
            ++displaySwitchSequence_;
            displaySwitch_.begin(displaySwitch_.target(), format);
            armSwitchTimeout();
            displayPausePending_ = true;
            return beginPausedDisplaySwitch(true);
        }
        if (restoringFormat_)
            retryAfterRelease_ = applied && nextCandidate_.has_value();
        fallback = false;
        // A display identity conflict must never reopen the input barrier.
        if (uncertain && displaySnapshot_.value("activeDisplayId").toString() != displaySwitch_.target())
            return settleDisplaySwitch(message, true, false, false);
        uncertain = false;
    }
    if (std::exchange(cadenceOnly_, false))
        return settleDisplaySwitch(message, false, applied, false);
    if (uncertain && !format.valid())
        return settleDisplaySwitch(message, true, false, false);
    if (uncertain) {
        // Let the player decide if the pointer can be released. A missing
        // first frame must never be treated as permission to resume input.
        applied = false;
        if (!displayRequest_.isNull()) {
            transport_.cancelRequest(Channel::Display, displayRequest_);
            clearRequest();
        }
    }

    if (!transport_.sendDisplayCommand(StreamSession::DisplayRelease)) {
        emit releaseUnconfirmed();
        return settleDisplaySwitch(SessionControlText::tr("无法确认鼠标已恢复。"), true, false, false);
    }
    const bool failedFormat = format.chroma && (restoringFormat_ || !applied);
    const auto outcome = ReleaseOutcome{failedFormat ? SessionControlText::tr("画面格式切换未成功，已保留原设置。") : message,
                                        applied && !failedFormat, fallback};
    if (!transport_.displayReleaseNeedsReply())
        return settleDisplaySwitch(outcome.message, false, outcome.applied, outcome.fallback);

    releasePending_ = outcome;
    const auto sequence = displaySwitchSequence_;
    QTimer::singleShot(barrierTimeoutMs, Qt::PreciseTimer, this, [this, sequence] {
        if (displaySwitchSequence_ == sequence)
            confirmDisplayRelease(false);
    });
    emit changed();
}

void DisplaySessionController::confirmDisplayRelease(bool released)
{
    const auto outcome = std::exchange(releasePending_, std::nullopt);
    if (!outcome) {
        if (released && releaseBlocked_) {
            releaseBlocked_ = false;
            refresh();
            emit changed();
        }
        return;
    }
    if (released) {
        settleDisplaySwitch(outcome->message, false, outcome->applied, outcome->fallback);
    } else {
        emit releaseUnconfirmed();
        if (displaySwitch_.format().valid() && !releaseRetried_ &&
            transport_.sendDisplayCommand(StreamSession::DisplayRelease)) {
            releaseRetried_ = true;
            releasePending_ = outcome;
            const auto sequence = ++displaySwitchSequence_;
            QTimer::singleShot(barrierTimeoutMs, Qt::PreciseTimer, this, [this, sequence] {
                if (displaySwitchSequence_ == sequence) confirmDisplayRelease(false);
            });
            return;
        }
        settleDisplaySwitch(SessionControlText::tr("无法确认鼠标已恢复。"), true, false, false);
    }
}

void DisplaySessionController::settleDisplaySwitch(const QString &message, bool uncertain, bool applied, bool fallback)
{
    const bool configuring = displaySwitch_.format().valid();
    const auto target = displaySwitch_.target();
    const auto next = std::exchange(nextCandidate_, std::nullopt);
    const bool retry = std::exchange(retryAfterRelease_, false) && !uncertain;
    if (configuring && uncertain) releaseBlocked_ = true;
    if (displaySwitch_.format().chroma)
        refreshAfterRejection_ = !applied;
    const bool refreshInventory = std::exchange(refreshAfterRejection_, false);
    const int requested = std::exchange(fpsAfterSelection_, 0);
    queuedSelection_.clear();
    displaySwitch_.clear();
    // After a host rejection or a confirmed rollback, first cancel the
    // player's old preparation and revalidate the inventory and permissions.
    if (retry && next && privacyAllowsChanges_() && startDisplayOperation("list", {}, true) &&
        beginDisplaySwitch(target, *next)) {
        setDisplayMessage({});
        emit changed();
        return;
    }
    setDisplayMessage(message);
    if (uncertain && !displayRequest_.isNull()) {
        transport_.cancelRequest(Channel::Display, displayRequest_);
        clearRequest();
    }
    if (requested) {
        const auto format = AuroraDisplayControls::videoFormat(displaySnapshot_);
        const auto id = displaySnapshot_.value("activeDisplayId").toString();
        const auto next = applied && !uncertain
            ? aurora_cadence_followup(requested, format.fps,
                format.valid() && displaySnapshot_.value("canSetFps").toBool())
            : AURORA_FPS_DISCARD;
        if (next == AURORA_FPS_REQUEST &&
            beginDisplaySwitch(id, {format.width, format.height, requested}))
            return;
        if (next == AURORA_FPS_CONFIRMED)
            transport_.sendDisplayCommand(QByteArray(StreamSession::VideoCadence) +
                                          QByteArray::number(requested) + '\n');
        emit formatChangeFinished(next == AURORA_FPS_CONFIRMED, false, message);
    }
    if (uncertain) {
        if (configuring) {
            emit formatChangeFinished(false, false, message);
            emit changed();
            return;
        }
        emit changed();
        emit stopRequested();
        return;
    }
    if (refreshInventory) {
        topologyPoll_.start(150);
    }
    if (configuring)
        emit formatChangeFinished(applied, fallback, message);
    emit changed();
}

void DisplaySessionController::reset()
{
    nextCandidate_.reset();
    retryAfterRelease_ = releaseRetried_ = releaseBlocked_ = false;
    presentedFormat_ = 0;
    localVideoFormats_ = 0;
    hardwareVideoFormats_ = 0;
    restoringFormat_ = submittedFormat_ = false;
    supersededGeneration_ = 0;
    privacyDisplayPoll_.stop();
    discoveryPoll_.stop();
    topologyPoll_.stop();
    discoveryAttempts_ = 0;
    unsupportedInventorySeen_ = false;
    privacyDisplayRefresh_.clear();
    if (!displayRequest_.isNull())
        transport_.cancelRequest(Channel::Display, displayRequest_);
    displayPausePending_ = false;
    formatPreparationPending_ = false;
    releasePending_.reset();
    fpsAfterSelection_ = 0;
    queuedSelection_.clear();
    cadenceOnly_ = false;
    waitingForInventory_ = false;
    ++displaySwitchSequence_;
    refreshAfterRejection_ = false;
    recheckingDisplays_ = false;
    displaySwitch_.clear();
    displaySnapshot_.clear();
    inventoryChange_ = {};
    setDisplayMessage({});
    emit changed();
}

void DisplaySessionController::clearRequest()
{
    displayRequest_ = {};
    displayOperation_.clear();
    silentList_ = false;
    discardPrivacyInventory_ = false;
}

void DisplaySessionController::refreshAfterPrivacyChange(bool displayOff)
{
    discardPrivacyInventory_ = !displaySwitch_.active() && displayOperation_ == QLatin1String("list");
    privacyDisplayRefresh_.begin(displaySnapshot_.value(QStringLiteral("activeDisplayId")).toString(), displayOff);
    refreshPrivacyDisplay();
}

void DisplaySessionController::refreshPrivacyDisplay()
{
    const auto context = transport_.context();
    if (!privacyDisplayRefresh_.pending() || !context.streaming || !context.displayAvailable || context.finishing)
        return;
    if (displaySwitch_.active() || !startDisplayOperation(QStringLiteral("list"), {}, true))
        privacyDisplayPoll_.start(displayPollMs);
}

} // namespace Aurora::SessionControl
