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

constexpr int displayPollMs = 350;
constexpr int topologyPollMs = 4000;
constexpr int barrierTimeoutMs = 2200;
// Check just after DisplaySwitch's 18-second deadline.
constexpr int switchTimeoutMs = 18050;

} // namespace

DisplaySessionController::DisplaySessionController(SessionControlTransport &transport,
                                                   std::function<bool()> privacyAllowsChanges,
                                                   std::function<bool()> restoreVideoFormat)
    : transport_(transport), privacyAllowsChanges_(std::move(privacyAllowsChanges)),
      restoreVideoFormat_(std::move(restoreVideoFormat))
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
    return displaySwitch_.active() || (!displayRequest_.isNull() && displayOperation_ != QLatin1String("list"));
}

QVariantMap DisplaySessionController::state() const
{
    auto state = displaySnapshot_;
    state.insert(QStringLiteral("busy"), !displayRequest_.isNull() || displaySwitch_.active());
    state.insert(QStringLiteral("switchTarget"), displaySwitch_.target());
    state.insert(QStringLiteral("creating"), displayOperation_ == QLatin1String("create"));
    state.insert(QStringLiteral("message"), displayMessage_);
    if (!privacyAllowsChanges_()) {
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
    QVariantMap current, QVariantMap requested, const QSize &reportedVideoSize) const
{
    if (!privacyAllowsChanges_() || !displaySnapshot_.value(QStringLiteral("canConfigure")).toBool())
        return {};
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
    if (!context.displayAvailable || !context.controlsAvailable || !displayRequest_.isNull() ||
        displaySwitch_.active() || (!reading && !privacyAllowsChanges_())) {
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
        if (!beginDisplaySwitch(id)) {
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
    if (!context.displayAvailable || !context.controlsAvailable || !privacyAllowsChanges_() ||
        !target || id != QString::number(target) ||
        ((format.width || format.height || format.fps) && !format.valid()) ||
        !displayRequest_.isNull() || displaySwitch_.active() ||
        !transport_.sendDisplayCommand(StreamSession::DisplayPause))
        return false;
    displaySwitch_.begin(id, format);
    displayPausePending_ = true;
    setDisplayMessage({});
    const auto sequence = ++displaySwitchSequence_;
    QTimer::singleShot(barrierTimeoutMs, this, [this, sequence] {
        if (displaySwitchSequence_ == sequence && displayPausePending_)
            finishDisplaySwitch(SessionControlText::tr("主控播放进程未能暂停鼠标，串流已结束。"), true);
    });
    QTimer::singleShot(switchTimeoutMs, Qt::PreciseTimer, this, [this, sequence, format] {
        if (displaySwitchSequence_ == sequence && displaySwitch_.active() && !releasePending_ && displaySwitch_.expired())
            finishDisplaySwitch(format.valid() ? SessionControlText::tr("未能确认画面设置，串流已结束。") :
                SessionControlText::tr("切换显示器超时，串流已结束。"), true);
    });
    return true;
}

void DisplaySessionController::beginPausedDisplaySwitch(bool paused)
{
    if (!displayPausePending_ || !displaySwitch_.active())
        return;
    displayPausePending_ = false;
    const auto format = displaySwitch_.format();
    if (format.valid()) {
        const auto parameters = format.arguments().join(QLatin1Char(',')).toLatin1();
        if (!paused || !transport_.sendDisplayCommand(QByteArray(StreamSession::VideoFormatPrepare) + parameters + '\n'))
            return finishDisplaySwitch(SessionControlText::tr("当前播放组件无法热切换画面。"), false, false, true);
        formatPreparationPending_ = true;
        const auto sequence = displaySwitchSequence_;
        QTimer::singleShot(barrierTimeoutMs, this, [this, sequence] {
            if (displaySwitchSequence_ == sequence && formatPreparationPending_)
                beginPreparedVideoFormat(false);
        });
        return;
    }
    if (!paused || !startDisplayOperation(QStringLiteral("select"), displaySwitch_.target()))
        finishDisplaySwitch(SessionControlText::tr("当前串流无法切换显示器。"));
}

void DisplaySessionController::beginPreparedVideoFormat(bool prepared)
{
    if (!formatPreparationPending_ || !displaySwitch_.active())
        return;
    formatPreparationPending_ = false;
    if (!prepared)
        return finishDisplaySwitch(SessionControlText::tr("当前播放组件无法热切换画面。"), false, false, true);
    if (!startDisplayOperation(QStringLiteral("configure"), displaySwitch_.target()))
        finishDisplaySwitch(SessionControlText::tr("无法发送画面设置，请重试。"));
}

bool DisplaySessionController::startDisplayOperation(const QString &operation, const QString &id, bool silentList)
{
    const auto context = transport_.context();
    if (!displayRequest_.isNull() || !context.displayAvailable || !context.controlsAvailable)
        return false;
    const auto token = QUuid::createUuid();
    const auto format = operation == QLatin1String("configure") ? displaySwitch_.format() :
        AuroraDisplayControls::VideoFormat{};
    Request request{token, Control::Operation::DisplayControl};
    request.display = {operation, id.toUInt(),
        operation == QLatin1String("create") ? (token.data1 ? token.data1 : 1u) : 0u,
        format.width, format.height, format.fps};
    if (!transport_.startRequest(Channel::Display, request))
        return false;

    displayRequest_ = token;
    displayOperation_ = operation;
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
        const auto progress = displaySwitch_.observe(snapshot, operation == QLatin1String("configure"));
        if (progress == Progress::Applied)
            return finishDisplaySwitch({}, false, true);
        if (progress == Progress::Unsupported)
            return finishDisplaySwitch(SessionControlText::tr("被控端不支持这组实时画面设置。"), false, false, true);
        if (progress == Progress::Rejected) {
            refreshAfterRejection_ = true;
            return finishDisplaySwitch(configuring ? SessionControlText::tr("被控端未接受画面设置。") : SessionControlText::tr("被控端未能切换显示器。"));
        }
        if (progress == Progress::Uncertain)
            return finishDisplaySwitch(SessionControlText::tr("无法确认鼠标目标，串流已结束。"), true);
        if (progress == Progress::Present) {
            const QByteArray request = QByteArray(StreamSession::DisplayPresent) +
                QByteArray::number(displaySwitch_.generation()) + ',' + QByteArray::number(displaySwitch_.firstFrame()) + '\n';
            if (!transport_.sendDisplayCommand(request))
                return finishDisplaySwitch(SessionControlText::tr("无法确认新画面，串流已结束。"), true);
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
    if (uncertain)
        return settleDisplaySwitch(message, true, false, false);

    if (!transport_.sendDisplayCommand(StreamSession::DisplayRelease)) {
        emit releaseUnconfirmed();
        return settleDisplaySwitch(SessionControlText::tr("无法确认鼠标已恢复。"), true, false, false);
    }
    if (!transport_.displayReleaseNeedsReply())
        return settleDisplaySwitch(message, false, applied, fallback);

    releasePending_ = ReleaseOutcome{message, applied, fallback};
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
    if (!outcome)
        return;
    if (released) {
        settleDisplaySwitch(outcome->message, false, outcome->applied, outcome->fallback);
    } else {
        emit releaseUnconfirmed();
        settleDisplaySwitch(SessionControlText::tr("无法确认鼠标已恢复。"), true, false, false);
    }
}

void DisplaySessionController::settleDisplaySwitch(const QString &message, bool uncertain, bool applied, bool fallback)
{
    const bool configuring = displaySwitch_.format().valid();
    const bool refreshInventory = std::exchange(refreshAfterRejection_, false);
    displaySwitch_.clear();
    setDisplayMessage(message);
    if (uncertain && !displayRequest_.isNull()) {
        transport_.cancelRequest(Channel::Display, displayRequest_);
        clearRequest();
    }
    if (uncertain) {
        if (configuring && restoreVideoFormat_ && restoreVideoFormat_()) {
            emit changed();
            return;
        }
        if (configuring)
            emit formatChangeFinished(false, false, message);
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
    ++displaySwitchSequence_;
    refreshAfterRejection_ = false;
    recheckingDisplays_ = false;
    displaySwitch_.clear();
    displaySnapshot_.clear();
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
