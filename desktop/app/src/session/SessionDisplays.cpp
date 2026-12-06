// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"

#include "../../../runtime/stream/AuroraStreamSessionProtocol.h"
#include "StreamProcess.h"

#include <algorithm>
#include <utility>

namespace Aurora::Session {
namespace Control = Stream::Control;

QVariantMap SessionSupervisor::displayState() const
{
    auto state = displaySnapshot_;
    state.insert(QStringLiteral("busy"), !displayRequest_.isNull() || displaySwitch_.active());
    state.insert(QStringLiteral("switchTarget"), displaySwitch_.target());
    state.insert(QStringLiteral("creating"), displayOperation_ == QLatin1String("create"));
    state.insert(QStringLiteral("message"), displayMessage_);
    return state;
}

bool SessionSupervisor::requestDisplay(const QString &operation, const QString &id)
{
    const bool reading = operation == QLatin1String("list");
    const bool creating = operation == QLatin1String("create");
    const bool selecting = operation == QLatin1String("select");
    if (!displayControl_ || !hasWindowsVideo() || !canUseSessionControls() || !displayRequest_.isNull() ||
        displaySwitch_.active() || (!reading && !privacyAllowsPlaybackReplacement())) {
        if (!reading && displayRequest_.isNull()) {
            displayMessage_ = tr("暂时无法更改显示器，请确认隐私保护已关闭。");
            emit displaysChanged();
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
            displayMessage_ = tr("当前串流无法切换显示器。");
            emit displaysChanged();
            return false;
        }
        emit displaysChanged();
        return true;
    }
    return startDisplayOperation(operation, id);
}

bool SessionSupervisor::beginDisplaySwitch(const QString &id, AuroraDisplayControls::VideoFormat format)
{
    if (!displayRequest_.isNull() || displaySwitch_.active() ||
        !sendDisplayCommand(StreamSession::DisplayPause))
        return false;
    displaySwitch_.begin(id, format);
    displayPausePending_ = true;
    displayMessage_.clear();
    const auto sequence = ++displaySwitchSequence_;
    QTimer::singleShot(2200, this, [this, sequence] {
        if (displaySwitchSequence_ == sequence && displayPausePending_)
            finishDisplaySwitch(tr("主控播放进程未能暂停鼠标，串流已结束。"), true);
    });
    QTimer::singleShot(18050, Qt::PreciseTimer, this, [this, sequence, format] {
        if (displaySwitchSequence_ == sequence && displaySwitch_.active() && displaySwitch_.expired())
            finishDisplaySwitch(format.valid() ? tr("未能确认画面设置，串流已结束。") :
                tr("切换显示器超时，串流已结束。"), true);
    });
    return true;
}

void SessionSupervisor::beginPausedDisplaySwitch(bool paused)
{
    if (!displayPausePending_ || !displaySwitch_.active())
        return;
    displayPausePending_ = false;
    const auto format = displaySwitch_.format();
    if (format.valid()) {
        const auto parameters = format.arguments().join(QLatin1Char(',')).toLatin1();
        if (!paused || !sendDisplayCommand(QByteArray(StreamSession::VideoFormatPrepare) + parameters + '\n'))
            return finishDisplaySwitch(tr("当前播放组件无法热切换画面。"), false, false, true);
        formatPreparationPending_ = true;
        const auto sequence = displaySwitchSequence_;
        QTimer::singleShot(2200, this, [this, sequence] {
            if (displaySwitchSequence_ == sequence && formatPreparationPending_)
                beginPreparedVideoFormat(false);
        });
        return;
    }
    if (!paused || !startDisplayOperation(QStringLiteral("select"), displaySwitch_.target()))
        finishDisplaySwitch(tr("当前串流无法切换显示器。"));
}

void SessionSupervisor::beginPreparedVideoFormat(bool prepared)
{
    if (!formatPreparationPending_ || !displaySwitch_.active())
        return;
    formatPreparationPending_ = false;
    if (!prepared)
        return finishDisplaySwitch(tr("当前播放组件无法热切换画面。"), false, false, true);
    if (!startDisplayOperation(QStringLiteral("configure"), displaySwitch_.target()))
        finishDisplaySwitch(tr("无法发送画面设置，请重试。"));
}

bool SessionSupervisor::sendDisplayCommand(const QByteArray &command)
{
    return worker_ && worker_->state() == QProcess::Running &&
        worker_->processEnvironment().contains(StreamSession::DisplayChannel) &&
        worker_->write(command) == command.size();
}

bool SessionSupervisor::startDisplayOperation(const QString &operation, const QString &id)
{
    if (!displayControl_ || !displayRequest_.isNull() || !hasWindowsVideo() || !canUseSessionControls())
        return false;
    const auto token = QUuid::createUuid();
    const auto attempt = attempt_;
    const auto &route = *controlRoute_;
    const auto format = operation == QLatin1String("configure") ? displaySwitch_.format() :
        AuroraDisplayControls::VideoFormat{};
    Control::Authorization grant{token, Control::Operation::DisplayControl, executable_, route.selected, route.revalidated,
        route.checkedRelay, lease_, [this, attempt](const QUuid &request) {
            return attempt_ == attempt && displayRequest_ == request && canUseSessionControls() && hasWindowsVideo();
        }, {}, resolved_.certificateSha256, {}, {operation, id.toUInt(),
            operation == QLatin1String("create") ? (token.data1 ? token.data1 : 1u) : 0u,
            format.width, format.height, format.fps}};
    if (!displayControl_->start(std::move(grant)))
        return false;

    displayRequest_ = token;
    displayOperation_ = operation;
    if (operation != QLatin1String("list")) {
        recheckingDisplays_ = false;
        displayMessage_.clear();
        emit displaysChanged();
    }
    return true;
}

void SessionSupervisor::displayFinished(const QUuid &token, const Control::Result &result)
{
    if (token != displayRequest_)
        return;
    displayRequest_ = {};
    const auto operation = std::exchange(displayOperation_, {});
    if (pendingFinish_) {
        completeFinish();
        return;
    }
    if (!hasWindowsVideo())
        return;

    auto snapshot = AuroraDisplayControls::snapshot(result.displaySnapshot);
    if (!snapshot.isEmpty()) {
        privacyDisplayRefresh_.observe(snapshot);
        displaySnapshot_ = snapshot;
    }
    if (privacyDisplayRefresh_.pending())
        privacyDisplayPoll_.start(250);
    if (displaySwitch_.active()) {
        recheckingDisplays_ = false;
        const bool configuring = displaySwitch_.format().valid();
        if (configuring && operation == QLatin1String("configure") &&
            result.status == Control::Status::CapabilityUnavailable)
            return finishDisplaySwitch(tr("被控端不支持热切换画面。"), false, false, true);
        using Progress = AuroraDisplayControls::SwitchProgress;
        const auto progress = displaySwitch_.observe(snapshot, operation == QLatin1String("configure"));
        if (progress == Progress::Applied)
            return finishDisplaySwitch({}, false, true);
        if (progress == Progress::Unsupported)
            return finishDisplaySwitch(tr("被控端不支持这组实时画面设置。"), false, false, true);
        if (progress == Progress::Rejected)
            return finishDisplaySwitch(configuring ? tr("被控端未接受画面设置。") : tr("被控端未能切换显示器。"));
        if (progress == Progress::Uncertain)
            return finishDisplaySwitch(tr("无法确认鼠标目标，串流已结束。"), true);
        if (progress == Progress::Present) {
            const QByteArray request = QByteArray(StreamSession::DisplayPresent) +
                QByteArray::number(displaySwitch_.generation()) + ',' + QByteArray::number(displaySwitch_.firstFrame()) + '\n';
            if (!sendDisplayCommand(request))
                return finishDisplaySwitch(tr("无法确认新画面，串流已结束。"), true);
            displaySwitch_.presentationRequested();
        }
        const auto sequence = displaySwitchSequence_;
        QTimer::singleShot(250, this, [this, sequence] {
            if (displaySwitchSequence_ == sequence && displaySwitch_.active())
                startDisplayOperation(QStringLiteral("list"));
        });
        emit displaysChanged();
        return;
    }
    const bool rechecking = std::exchange(recheckingDisplays_, false);
    if (!snapshot.isEmpty()) {
        const auto status = snapshot.value(QStringLiteral("status")).toString();
        if (operation == QLatin1String("create") && status == QLatin1String("capacity"))
            displayMessage_ = tr("当前会话已达到虚拟显示器上限。");
        else if (operation == QLatin1String("create") && status == QLatin1String("unavailable"))
            displayMessage_ = tr("被控端当前没有可用的虚拟显示器。");
        else if (status != QLatin1String("ok") || rechecking)
            displayMessage_ = tr("被控端未确认显示器变更。");
        else
            displayMessage_.clear();
    } else if (operation != QLatin1String("list")) {
        recheckingDisplays_ = requestDisplay(QStringLiteral("list"));
        displayMessage_ = recheckingDisplays_ ? tr("正在重新确认显示器状态…") : tr("未收到显示器变更确认。");
    } else if (rechecking || !displayMessage_.isEmpty()) {
        displayMessage_ = tr("未能重新确认显示器状态。");
    }
    emit displaysChanged();
}

void SessionSupervisor::finishDisplaySwitch(const QString &message, bool uncertain, bool applied, bool fallback)
{
    const bool configuring = displaySwitch_.format().valid();
    displayPausePending_ = false;
    formatPreparationPending_ = false;
    recheckingDisplays_ = false;
    displaySwitch_.clear();
    displayMessage_ = message;
    if (uncertain || !sendDisplayCommand(StreamSession::DisplayRelease)) {
        if (configuring && restoreVideoFormat()) {
            emit displaysChanged();
            return;
        }
        if (configuring)
            finishVideoFormatChange(false, false, message);
        emit displaysChanged();
        requestStop();
        return;
    }
    if (configuring)
        finishVideoFormatChange(applied, fallback, message);
    emit displaysChanged();
}

void SessionSupervisor::resetDisplays()
{
    privacyDisplayPoll_.stop();
    privacyDisplayRefresh_.clear();
    if (!displayRequest_.isNull())
        displayControl_->cancel(displayRequest_);
    displayPausePending_ = false;
    formatPreparationPending_ = false;
    recheckingDisplays_ = false;
    displaySwitch_.clear();
    displaySnapshot_.clear();
    displayMessage_.clear();
    emit displaysChanged();
}

void SessionSupervisor::refreshPrivacyDisplay()
{
    if (privacyDisplayRefresh_.pending() && !requestDisplay(QStringLiteral("list")))
        privacyDisplayPoll_.start(250);
}

} // namespace Aurora::Session
