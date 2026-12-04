// SPDX-License-Identifier: GPL-3.0-only
#include "NativeDesktop.h"

#include <QCoreApplication>

namespace {

using Aurora::Host::HostLayout;
using Aurora::Host::HostServiceProvisioner;
using Mode = HostServiceProvisioner::Mode;
using Backend = Aurora::Host::LifecycleController::Backend;
using Phase = Aurora::Host::LifecycleController::Phase;

bool canOfferMigration()
{
    const auto layout = HostLayout::installed();
    return layout && HostServiceProvisioner::canOfferMigration(layout->profileDirectory());
}

} // namespace

void NativeDesktop::initializeHostProvisioning()
{
    auto provisioner = std::make_unique<HostServiceProvisioner>(QCoreApplication::applicationDirPath());
    if (!provisioner->available())
        return;
    portableHostPackage = provisioner->portablePackage();
    portableHostOfferPending = portableHostPackage && portableHostAvailable;
    hostProvisioner = std::move(provisioner);
    connect(hostProvisioner.get(), &HostServiceProvisioner::finished, this, &NativeDesktop::hostProvisionerFinished);
    connect(host.get(), &Aurora::Host::LifecycleController::stateChanged, this, [this] {
        offerPortableHostProvisioning();
        advanceHostProvisioning();
    });
    hostProvisionDeadline.setSingleShot(true);
    connect(&hostProvisionDeadline, &QTimer::timeout, this, [this] {
        if (!hostProvision)
            return;
        const auto failure = hostProvision->mode == Mode::Remove ? HostProvisionFailure::Remove : HostProvisionFailure::Install;
        finishHostProvisioning(tr("安装程序已退出，但暂未能确认 Windows 服务状态。"), failure);
    });
}

void NativeDesktop::offerPortableHostProvisioning()
{
    if (!portableHostOfferPending || hostProvision || !snapshot.value(QStringLiteral("windowVisible")).toBool())
        return;
    const auto state = host->state();
    if (state.backend == Backend::Detecting ||
        (state.backend == Backend::WindowsService && !state.serviceStatusKnown) ||
        state.phase == Phase::Starting || state.phase == Phase::Stopping || state.phase == Phase::Restarting)
        return;

    portableHostOfferPending = false;
    if (preferences.claimPortableHostProvisioning() != Aurora::Preferences::StartupClaim::Claimed ||
        state.backend != Backend::Portable)
        return;

    beginHostProvisioning(canOfferMigration() ? Mode::OfferMigration : Mode::Install, false);
}

bool NativeDesktop::handleHostProvisioning(const QString &action)
{
    if (!action.startsWith(QLatin1String("hostProvision")))
        return false;
    if (!hostProvisioner || hostProvision)
        return true;

    const auto state = host->state();
    if (state.backend == Backend::Detecting || state.phase == Phase::Starting ||
        state.phase == Phase::Stopping || state.phase == Phase::Restarting)
        return true;

    if (portableHostPackage && action != QLatin1String("hostProvisionRemove")) {
        if (action == QLatin1String("hostProvisionRetry") && state.backend == Backend::Portable &&
            preferences.portableHostProvisioningFailed())
            beginHostProvisioning(canOfferMigration() ? Mode::OfferMigration : Mode::Install, false);
        return true;
    }

    if (action == QLatin1String("hostProvisionCheckMigration")) {
        hostMigrationAvailable = state.backend == Backend::Portable && canOfferMigration();
        publishHostState();
        return true;
    }

    const bool remove = action == QLatin1String("hostProvisionRemove");
    const bool migrate = action == QLatin1String("hostProvisionMigrate");
    if (!remove && !migrate && action != QLatin1String("hostProvisionInstall"))
        return true;
    if (remove ? state.backend != Backend::WindowsService : state.backend != Backend::Portable)
        return true;
    if (migrate && (!hostMigrationAvailable || !canOfferMigration())) {
        hostMigrationAvailable = false;
        finishHostProvisioning(tr("原有配对已变化，请重新确认是否迁移。"), HostProvisionFailure::Install);
        return true;
    }

    beginHostProvisioning(remove ? Mode::Remove : migrate ? Mode::Migrate : Mode::Install, !remove);
    return true;
}

void NativeDesktop::beginHostProvisioning(Mode mode, bool enableHosting)
{
    const auto state = host->state();
    const bool remove = mode == Mode::Remove;
    hostProvisionFeedback = remove ? tr("正在卸载锁屏服务…") : tr("正在准备锁屏远控…");
    hostProvisionFailure = HostProvisionFailure::None;
    hostProvision = HostProvisionRequest{mode, HostProvisionStage::StoppingPortable,
        !remove && preferences.managedHostAllowed(), enableHosting};
    if (!remove && (state.phase == Phase::Ready || state.cleanupPending)) {
        if (!host->stop())
            finishHostProvisioning(tr("请先关闭便携被控，再启用锁屏远控。"), HostProvisionFailure::Install);
    } else {
        advanceHostProvisioning();
    }
    publishHostState();
}

void NativeDesktop::advanceHostProvisioning()
{
    if (!hostProvision)
        return;
    const auto state = host->state();
    const auto mode = hostProvision->mode;
    if (hostProvision->stage == HostProvisionStage::StoppingPortable) {
        if (state.phase == Phase::Stopping)
            return;
        if (mode != Mode::Remove) {
            if (state.backend != Backend::Portable || state.cleanupPending || state.phase == Phase::Ready) {
                finishHostProvisioning(tr("未能确认便携被控已退出，未启动锁屏服务安装。"),
                                       HostProvisionFailure::Install);
                return;
            }
            if (mode == Mode::Migrate && !canOfferMigration()) {
                finishHostProvisioning(tr("原有配对已变化，请重新确认是否迁移。"),
                                       HostProvisionFailure::Install, hostProvision->resumePortableOnFailure);
                return;
            }
        }

        hostProvision->stage = HostProvisionStage::RunningSetup;
        QString error;
        bool cancelled = false;
        if (!hostProvisioner->start(mode, cancelled, error))
            hostProvisionerFinished(false, cancelled, error);
        return;
    }

    if (hostProvision->stage != HostProvisionStage::CheckingService)
        return;
    if (mode == Mode::Remove) {
        if (state.backend == Backend::Portable) {
            finishHostProvisioning(tr("锁屏服务已卸载。"), HostProvisionFailure::None, preferences.managedHostAllowed());
        }
    } else if (state.backend == Backend::WindowsService && state.serviceStatusKnown) {
        const bool enableHosting = hostProvision->enableHosting;
        const bool remembered = !enableHosting || preferences.setManagedHostAllowed(true);
        finishHostProvisioning(remembered ? tr("锁屏服务已安装。")
            : tr("锁屏服务已安装，但无法保存本机被控状态。"),
            remembered ? HostProvisionFailure::None : HostProvisionFailure::Preference);
        if (!state.serviceActive && (enableHosting || preferences.managedHostAllowed()))
            host->start();
    }
}

void NativeDesktop::hostProvisionerFinished(bool success, bool cancelled, const QString &message)
{
    if (!hostProvision)
        return;
    if (!success) {
        const auto failure = cancelled ? HostProvisionFailure::None
            : hostProvision->mode == Mode::Remove ? HostProvisionFailure::Remove : HostProvisionFailure::Install;
        finishHostProvisioning(message, failure, hostProvision->resumePortableOnFailure);
        return;
    }
    hostProvision->stage = HostProvisionStage::CheckingService;
    hostProvisionDeadline.start(10000);
    advanceHostProvisioning();
}

void NativeDesktop::finishHostProvisioning(const QString &message, HostProvisionFailure failure, bool resumePortable)
{
    hostProvisionDeadline.stop();
    if (portableHostPackage && hostProvision && hostProvision->mode != Mode::Remove)
        preferences.setPortableHostProvisioningFailed(failure == HostProvisionFailure::Install);
    hostProvision.reset();
    hostMigrationAvailable = false;
    hostProvisionFeedback = message;
    hostProvisionFailure = failure;
    if (resumePortable && portableHostAvailable && host->state().backend == Backend::Portable)
        host->start();
    publishHostState();
}
