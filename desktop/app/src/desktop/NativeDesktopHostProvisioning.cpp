// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"

#include <QCoreApplication>

namespace {

using Aurora::Host::HostServiceProvisioner;
using Mode = HostServiceProvisioner::Mode;
using Backend = Aurora::Host::LifecycleController::Backend;
using Phase = Aurora::Host::LifecycleController::Phase;

} // namespace

void NativeDesktop::initializeHostProvisioning()
{
    auto provisioner = std::make_unique<HostServiceProvisioner>(QCoreApplication::applicationDirPath());
    if (!provisioner->available())
        return;
    hostProvisioner = std::move(provisioner);
    connect(hostProvisioner.get(), &HostServiceProvisioner::finished, this, &NativeDesktop::hostProvisionerFinished);
    connect(host.get(), &Aurora::Host::LifecycleController::stateChanged, this, &NativeDesktop::advanceHostProvisioning);
    hostProvisionDeadline.setSingleShot(true);
    connect(&hostProvisionDeadline, &QTimer::timeout, this, [this] {
        if (!hostProvision)
            return;
        const auto failure = hostProvision->mode == Mode::Remove ? HostProvisionFailure::Remove : HostProvisionFailure::Install;
        if (hostProvision->upgrade && host->state().servicePayload == Aurora::Host::InstalledHostService::Payload::Different) {
            finishHostProvisioning(tr("安装程序已退出，但被控服务仍与当前 Aurora 包版本不一致。"), failure);
            return;
        }
        finishHostProvisioning(tr("安装程序已退出，但暂未能确认 Windows 服务状态。"), failure);
    });
}

bool NativeDesktop::handleHostProvisioning(const QString &action)
{
    const auto state = host->state();
    const bool install = action == QLatin1String("hostProvisionInstall") ||
        (action == QLatin1String("hostEnable") && !state.serviceInstalled);
    const bool upgrade = action == QLatin1String("hostProvisionUpgrade");
    const bool remove = action == QLatin1String("hostProvisionRemove");
    if (!install && !upgrade && !remove)
        return action.startsWith(QLatin1String("hostProvision"));

    if (!hostProvisioner || hostProvision || state.backend != Backend::WindowsService ||
        !state.serviceStatusKnown || state.phase == Phase::Starting || state.phase == Phase::Stopping ||
        state.phase == Phase::Restarting || state.serviceInstalled != (remove || upgrade) ||
        (upgrade && !state.serviceUpgradeNeeded()))
        return true;

    hostProvisionFeedback = upgrade ? tr("正在升级锁屏服务…") : remove ? tr("正在卸载锁屏服务…") : tr("正在安装锁屏服务…");
    hostProvisionFailure = HostProvisionFailure::None;
    const auto mode = remove ? Mode::Remove : Mode::Install;
    hostProvision = HostProvisionRequest{mode, HostProvisionStage::RunningSetup, upgrade};
    QString error;
    bool cancelled = false;
    if (!hostProvisioner->start(mode, cancelled, error))
        hostProvisionerFinished(false, cancelled, error);
    else
        publishHostState();
    return true;
}

void NativeDesktop::advanceHostProvisioning()
{
    if (!hostProvision || hostProvision->stage == HostProvisionStage::RunningSetup)
        return;
    const auto state = host->state();
    const bool install = hostProvision->mode == Mode::Install;
    if (state.backend != Backend::WindowsService || !state.serviceStatusKnown || state.serviceInstalled != install)
        return;

    if (hostProvision->upgrade) {
        // Setup replaces the service image in place and leaves the service stopped.
        if (state.phase == Phase::Stopped && hostProvision->stage == HostProvisionStage::CheckingService) {
            hostProvision->stage = HostProvisionStage::WaitingForReady;
            if (!host->start())
                finishHostProvisioning(tr("锁屏服务已升级，但未能启动。"), HostProvisionFailure::Install);
            return;
        }
        if (state.phase != Phase::Ready || state.serviceCompanion != Aurora::Host::InstalledHostService::Companion::Ready ||
            state.servicePayload == Aurora::Host::InstalledHostService::Payload::Different)
            return;
    }
    const bool remembered = preferences.setManagedHostAllowed(install);
    const auto message = hostProvision->upgrade ? tr("锁屏服务已升级，辅助服务已就绪。") : install ? tr("锁屏服务已安装。") : tr("锁屏服务已卸载。");
    finishHostProvisioning(remembered ? message : message + tr("无法保存本机被控状态。"),
                           remembered ? HostProvisionFailure::None : HostProvisionFailure::Preference);
    if (install && !state.serviceActive)
        host->start();
}

void NativeDesktop::hostProvisionerFinished(bool success, bool cancelled, const QString &message)
{
    if (!hostProvision)
        return;
    if (!success) {
        const auto failure = cancelled ? HostProvisionFailure::None
            : hostProvision->mode == Mode::Remove ? HostProvisionFailure::Remove : HostProvisionFailure::Install;
        finishHostProvisioning(message, failure);
        return;
    }
    hostProvision->stage = HostProvisionStage::CheckingService;
    hostProvisionDeadline.start(hostProvision->upgrade ? 60000 : 10000);
    advanceHostProvisioning();
}

void NativeDesktop::finishHostProvisioning(const QString &message, HostProvisionFailure failure)
{
    hostProvisionDeadline.stop();
    hostProvision.reset();
    hostProvisionFeedback = message;
    hostProvisionFailure = failure;
    publishHostState();
}
