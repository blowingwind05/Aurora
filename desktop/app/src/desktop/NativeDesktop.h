// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "NativeDevicePresence.h"
#include "DesktopLog.h"
#include "HomePreview.h"
#include "pairing/client/TailnetExchange.h"
#include "pairing/client/ClientGrantCache.h"
#include "pairing/host/EmbeddedPairingHost.h"
#include "pairing/host/PairingHostRetry.h"
#include "preferences/DesktopPreferences.h"
#include "platform/DesktopTray.h"
#include "platform/HostSleepPrevention.h"
#include "platform/StartupRegistration.h"
#include "session/SessionSupervisor.h"
#include "session/StreamPath.h"
#include "session/CompanionSession.h"
#include "host/LifecycleController.h"
#include "StreamProcess.h"
#include "tailscale/EmbeddedStatusClient.h"
#include "ui/avatar/AvatarLoader.h"
#include "wallpaper/host/HostWallpaper.h"
#include "wallpaper/client/WallpaperClient.h"
#ifdef Q_OS_WIN
#include "host/HostServiceProvisioner.h"
#include "pairing/systemhost/SystemPairingCoordinator.h"
#include "tailscale/system/SystemTailscaleClient.h"
#endif

#include <QObject>
#include <QDeadlineTimer>
#include <QJsonObject>
#include <QUrl>
#include <QVariantMap>

class QJsonObject;
class QTcpSocket;
class StreamSessionWindow;

class NativeDesktop final : public QObject
{
    Q_OBJECT

public:
    NativeDesktop(const QString &version, const QString &dataDirectory, StreamSessionWindow &streamWindow,
                  DesktopLog &log);
    ~NativeDesktop() override;
    const QVariantMap &state() const { return snapshot; }

    void start(bool packaged);
    void activate(const QString &page = {});
    void requestExit();
    bool updateBusy() const;
    void saveAutoUnlock(const QString &deviceId, int epoch, bool enabled, const QString &password);
    void clearUnlockPassword(const QString &deviceId, int epoch);
    Q_INVOKABLE void setFullScreenFloatingBall(bool enabled);
    Q_INVOKABLE void setFullScreenTopBarReveal(bool enabled);
    Q_INVOKABLE void setAdaptiveBitrateEnabled(bool enabled);
    void handleRequest(const QJsonObject &request);

signals:
    void stateChanged(const QVariantMap &next);

private:
    void initializeStartup();
    void initializeTray();
    void initializeHost();
#ifdef Q_OS_WIN
    enum class HostProvisionFailure { None, Install, Remove, Preference };
    void initializeHostProvisioning();
    bool handleHostProvisioning(const QString &action);
    void advanceHostProvisioning();
    void hostProvisionerFinished(bool success, bool cancelled, const QString &message);
    void finishHostProvisioning(const QString &message, HostProvisionFailure failure);
#endif
    void initializeDeviceWallpapers(const QString &runtime);
    QString cachedDeviceWallpaper(const Aurora::Discovery::Device &device) const;
    void refreshDeviceWallpapers();
    void fetchFirstSessionWallpaper();
    void tryWallpaperRoute();
    void checkWallpaperRoute();
    void releaseWallpaperPreview();
    void finishWallpaperPreview(Aurora::Wallpaper::FetchResult result);
    bool wallpaperEnabled() const;
    bool wallpaperRouteCurrent() const;
    void initializePairingHost();
    void refreshPairingHost(bool confirmed = false, bool retryDue = false);
    bool pairingHostReady() const;
    void retirePairingHost(bool expireGrants = true);
    void scheduleHostGrantExpiration(const QString &session);
    void expireHostClientGrants();
    QString pairingHostConfirmation() const;
    QString pairingHostFeedback() const;
    void readManualPairings();
    void approveManualPairing(const QJsonObject &request);
    bool handleHostAction(const QString &action);
    bool handleHostSettingsAction(const QString &action, const QJsonObject &request);
    bool readHostSettings(bool reportRefresh = false);
    void publishHostState();
    enum class HostRefresh { Idle, Starting, Reading, CheckingService, ApplyingPermissions };
    void finishHostRefresh(const QString &text, bool failed);
    enum class RefreshTarget { Devices, Account };
    struct TailnetRefresh {
        RefreshTarget target;
        quint64 generation;
        std::optional<QDeadlineTimer> deviceDeadline;
    };
    void startTailnetRefresh(RefreshTarget target);
    void finishTailnetRefresh(const QString &text, bool failed, const char *reason = "StatusUnavailable");
    void checkDeviceRefresh();
    quint64 nextTailnetStatusGeneration() const;
    void readTailnet(bool showRefresh = true);
    void receiveTailnetStatus(quint64 generation, const aurora::tailscale::StatusResult &result);
    void applyTailnetStatus(quint64 generation, const aurora::tailscale::StatusResult &result);
    bool handleTailnetAction(const QString &action, const QJsonObject &request);
    enum class TailnetChange { Logout, Provider, Profile };
    struct TailnetIntent
    {
        TailnetChange change;
        QString target;
        std::optional<aurora::tailscale::AccountIdentity> account;
        int revision;
    };
    struct TailnetSwitch
    {
        TailnetIntent intent;
        QString name;
        QString login;
        std::optional<QDeadlineTimer> statusDeadline;
        bool failed = false;
        bool verifyLogin = false;
        bool waitingForProviderStatus = false;
    };
    void startTailnetSwitch(const TailnetIntent &intent, const QString &name = {}, const QString &login = {});
    void finishTailnetSwitch(bool confirmed);
    void beginTailnetProviderSwitch();
    void verifyTailnetProfile(TailnetIntent intent);
    void clearTailnetContext();
    bool beginVerifiedTailnetChange(const TailnetIntent &intent);
    void changeTailnetProvider(bool embedded, const aurora::tailscale::StatusResult &verified);
#ifdef Q_OS_WIN
    void readSystemProfiles();
    void receiveSystemProfiles(quint64 generation, const aurora::tailscale::system::ProfilesResult &result);
    void receiveSystemAction(quint64 generation, const aurora::tailscale::system::ActionResult &result);
#endif
    void openTailnetLogin();
    void syncEmbeddedHost();
    void resumeTailnetAfterRetirement();
    void publishTailnetStatus(const aurora::tailscale::Status &status, bool refreshing = false);
    void refreshAccountAvatar(const aurora::tailscale::Status &status);
    void updateDeviceCatalog(const aurora::tailscale::Status &status, bool allowPreview = true);
    void refreshPreferences(const QJsonObject &request);
    void initializeCompanion();
    void initializePathObservation(const QString &directory);
    void updatePathObservation();
    void sampleStreamPath();
    QString streamPathLabel() const;
    void attachCompanion();
    void refreshCompanionPreferences();
    void publishCompanionState();
    void finishLogoutSecrets(bool success);
    bool catalogContains(const QString &deviceId, int epoch) const;
    void updateUnlockPassword(const QString &deviceId, bool enabled, const QString &password, bool clear);
    void changeClipboardSync(bool enabled);
    void initializeStreamSessions(const QString &applicationDirectory);
    void initializeDevicePower(const QString &runtime);
    bool handleDevicePower(const QString &action, const QJsonObject &request);
    void beginCompanionPower(const Aurora::Discovery::Device &device);
    void sendCompanionPower();
    void tryPowerRoute();
    void checkPowerRoute();
    void settleDevicePower(const QString &message = {}, bool failed = false);
    bool ownsDevicePower() const;
    bool handleConnectAction(const QString &action, const QJsonObject &request);
    void requestConnectionStatus();
    void connectionAccountReady(bool statusUnavailable);
    bool routeAvailable(const Aurora::Discovery::StreamHost &route) const;
    QString noDirectRouteMessage() const;
    void prepareNextRoute();
    void initializeRouteQuality();
    void updateRouteQuality();
    void beginRouteQuality();
    bool beginRouteRecovery();
    void beginRecoveryRouteQuality();
    bool probeSessionLanForRouteQuality();
    void routeLanProbed(quint64 request, const QList<QHostAddress> &addresses);
    void startRouteComparison();
    void probeNextRoute();
    void routeProbeFinished(std::optional<Aurora::Stream::RouteQuality> sample);
    bool ownsRouteQuality() const;
    void launchRouteProbe(const Aurora::Stream::Route &route);
    void endRouteQuality(bool comparisonFinished = false);
    aurora_route_plan_t routePlan(bool recovering = false) const;
    void queueRouteCandidates(const aurora_route_plan_t &plan);
    void receivePrepared(const Aurora::Session::PreparedSession &session);
    void routeChecked(quint64 request, const Aurora::Discovery::ServerInfo::CheckResult &result);
    void verifyStreamTrust();
    void cancelTrustCheck();
    void initializePairingClient();
    bool canProbePublicIpv6() const;
    void schedulePublicIpv6Probe();
    void probePublicIpv6();
    void cancelPublicIpv6Probe();
    void resetPublicIpv6();
    void rememberPublicIpv6(const QString &peerId, const QList<QHostAddress> &addresses);
    void updatePublicRoutes(const Aurora::Pairing::Client::Result &result);
    bool beginPairing();
    bool beginHostIdentity(Aurora::Pairing::RequestKind kind = Aurora::Pairing::RequestKind::HostRoutes);
    void renewClientGrant();
    void scheduleClientGrantRenewal(int delayMs);
    bool canQueryPublicFallback() const;
    bool beginTailscaleExchange(const QHostAddress &peerAddress, Aurora::Pairing::RequestKind kind);
    bool canPairOverRoute(const Aurora::Discovery::StreamHost &route) const;
    void pairingFinished(quint64 request, const Aurora::Pairing::Client::Result &result);
    void launchPreparedSession();
    Aurora::Preferences::StreamPreferences deviceStreamPreferences() const;
    bool changeVideoSetting(const QString &option, const QString &value);
    void finishVideoSetting(bool applied, const QUuid &attempt);
    void sessionFinished(const QUuid &attempt, quint64 generation, const Aurora::Session::SessionResult &result);
    void cancelConnection(const QString &reason = {});
    void failRoute(const QString &reason, bool tryNext);
    bool ownsConnection() const;
    void showConnectionProgress(const QString &message);
    void reportConnection(const QString &message, bool failed);

    struct Connection
    {
        QString peerId;
        QString name;
        aurora::tailscale::AccountIdentity account;
        bool embedded;
        // Created once per connection and carried over to each playback attempt.
        QString safetySessionId;
        QString hostPlatform;
        QDeadlineTimer statusDeadline{6000};
        std::optional<quint64> verificationGeneration;
        bool routesVerified = false;
        QPointer<QTimer> startupRace;
        bool waitingForEncoder = false;
        bool launched = false;
        bool streamingConfirmed = false;
        bool networkRescan = false;
        bool peerMissingInLastStatus = false;
        bool unlockHandedOff = false;
        bool retryRoute = false;
        bool pairingAttempted = false;
        bool clientGrantRequired = false;
        bool clientGranted = false;
        bool triedCachedGrant = false;
        bool grantRetried = false;
        QDeadlineTimer clientGrantDue{QDeadlineTimer::Forever};
        QQueue<Aurora::Discovery::StreamHost> routes;
        std::optional<Aurora::Discovery::StreamHost> pendingRouteSwitch;
        std::optional<Aurora::Discovery::StreamHost> selected;
        std::optional<Aurora::Discovery::StreamHost> preferredLan;
        std::optional<Aurora::Discovery::StreamHost> tailnetFallback;
        std::optional<Aurora::Discovery::StreamHost> preferAfterPairing;
        std::optional<Aurora::Session::PreparedSession> prepared;
        QByteArray certificateSha256;
        QByteArray resumeCertificateSha256;
        QByteArray publicCertificateSha256;
        QList<Aurora::Discovery::StreamHost> publicRoutes;
        QHash<QHostAddress, QDeadlineTimer> publicRetryAfter;
        bool requestedHostRoutes = false;
        bool lookingForPublicFallback = false;
        bool recoveringRoute = false;
        QDeadlineTimer routeSwitchCooldown;
        std::optional<Aurora::Session::SessionControlRoute> controls;
        Aurora::Preferences::StreamPreferenceSnapshot playbackPreferences;
        std::optional<Aurora::Preferences::SessionControlChange> pendingVideoSetting;
        QUuid attempt;
        quint64 probe = 0;
        QString failure;
    };

    const QString directory;
    DesktopLog &diagnostics;
    StreamSessionWindow &sessionWindow;
    std::unique_ptr<Aurora::LocalSecretStore> secretStore_;
    std::optional<aurora::tailscale::AccountIdentity> signingOutAccount_;
    Aurora::Preferences::GeneralPreferences preferences;
    Aurora::Preferences::StreamPreferences streamPreferences;
    Aurora::Platform::HostSleepPrevention sleepPrevention;
    QVariantMap snapshot;
    HomePreview homePreview;
    DesktopTray tray;
    std::unique_ptr<Aurora::Platform::StartupRegistration> startup;
    std::unique_ptr<Aurora::Host::LifecycleController> host;
    bool portableHostAvailable = false;
#ifdef Q_OS_WIN
    enum class HostProvisionStage { RunningSetup, CheckingService, WaitingForReady };
    struct HostProvisionRequest {
        Aurora::Host::HostServiceProvisioner::Mode mode;
        HostProvisionStage stage;
        bool upgrade = false;
    };
    std::unique_ptr<Aurora::Host::HostServiceProvisioner> hostProvisioner;
    std::optional<HostProvisionRequest> hostProvision;
    QTimer hostProvisionDeadline;
    QString hostProvisionFeedback;
    HostProvisionFailure hostProvisionFailure = HostProvisionFailure::None;
#endif
    std::unique_ptr<Aurora::Wallpaper::HostWallpaperUpdater> hostWallpaper;
    std::unique_ptr<NativeDevicePresence> localPresence;
    QString hostSettingsSession;
    QByteArray publishedWallpaperRevision;
    std::optional<Aurora::Host::SettingsSnapshot> hostSettings;
    QJsonObject hostSettingsReceipt;
    QString hostSettingsFeedback;
    QList<Aurora::Host::PendingPairing> manualPairings;
    QString hostPreferenceFeedback;
    HostRefresh hostRefresh = HostRefresh::Idle;
    bool hostRefreshForPermissions = false;
    QString hostRefreshFeedback;
    bool hostRefreshFailed = false;
    int hostRefreshRevision = 0;
    int preferenceRequestId = -1;
    std::unique_ptr<aurora::tailscale::EmbeddedStatusClient> tailnet;
    std::optional<Aurora::Pairing::EmbeddedHostContext> pairingHostContext;
    std::unique_ptr<Aurora::Pairing::EmbeddedPairingHost> embeddedPairingHost;
    Aurora::Pairing::PairingHostRetry pairingHostRetry;
    QTimer advertisementRetry;
    QTimer hostGrantExpirationRetry;
    QString pendingHostGrantExpiration;
    bool hostGrantExpirationInFlight = false;
#ifdef Q_OS_WIN
    std::unique_ptr<Aurora::Pairing::SystemPairingCoordinator> systemPairingHost;
    std::unique_ptr<aurora::tailscale::system::SystemTailscaleClient> systemTailnet;
    QVector<aurora::tailscale::system::Profile> profiles;
    quint64 profilesGeneration = 0;
    std::optional<quint64> profilesRequest;
    std::optional<quint64> systemAction;
    bool wantSystemProfiles = false;
#endif
    aurora::tailscale::Status tailnetStatus;
    std::unique_ptr<Aurora::Ui::AvatarLoader> accountAvatar;
    bool avatarVisible = false;
    QTimer tailnetPoll;
    QDeadlineTimer discoveryWarmup{0};
    QTimer tailnetSwitchRetry;
    QTimer deviceRefreshPoll;
    std::optional<TailnetRefresh> manualRefresh;
    QString accountRefreshFeedback;
    bool accountRefreshFailed = false;
    int accountRefreshRevision = 0;
    QString tailnetFeedback;
    QString tailnetNotice;
    int tailnetNoticeVersion = 0;
    int tailnetFocusVersion = 0;
    bool tailnetRuntimeNeedsLogin = false;
    bool tailnetBrowserPending = false;
    bool tailnetSwitchRetryAvailable = false;
    std::optional<TailnetSwitch> tailnetSwitch;
    std::optional<aurora::tailscale::AccountIdentity> catalogAccount;
    std::optional<TailnetIntent> tailnetConfirmation;
    std::optional<TailnetIntent> tailnetVerification;
    struct EmbeddedAdvertisement {
        std::optional<aurora::tailscale::AccountIdentity> account;
        bool hosting = false;
        bool bindRelay = false;
        QByteArray wallpaperRevision;
        bool operator==(const EmbeddedAdvertisement &other) const
        {
            return account == other.account && hosting == other.hosting && bindRelay == other.bindRelay
                && wallpaperRevision == other.wallpaperRevision;
        }
    };
    EmbeddedAdvertisement advertisedHost;
    std::optional<EmbeddedAdvertisement> pendingAdvertisement;
    quint64 tailnetGeneration = 0;
    int deviceEpoch = 0;
    int accountRevision = 1;
    int tailnetInvitation = 0;
    bool embeddedSelected = false;
    bool hasSystemRuntime = false;
    bool tailnetBusy = false;
    bool tailnetRefreshing = false;
    bool openLoginAfterStatus = false;
    bool embeddedHostBound = false;
    bool refreshAfterRetirement = false;
    std::unique_ptr<Aurora::Session::SessionSupervisor> sessionSupervisor;
    std::optional<Connection> connection;
    mutable bool hostStreamObserved = false;
    mutable QDeadlineTimer deferHostUpdate{0};
    std::unique_ptr<aurora::tailscale::EmbeddedStatusClient> systemPathObserver;
    Aurora::Session::StreamPath streamPath;
    QElapsedTimer pathClock;
    QTimer pathPoll, pathExpiry;
    std::unique_ptr<Aurora::Session::CompanionSession> companion_;
    bool clipboardEnabled_ = true, autoUnlockEnabled_ = false, hasUnlockPassword_ = false;
    int unlockDialogRevision_ = 0;
    QString companionUnavailable_, clipboardSaveError_, unlockSaveError_, unlockReadError_;

    enum class RouteCheckMode { Playing, Recovery };

    struct RouteQualityCheck
    {
        QUuid attempt;
        quint64 generation;
        RouteCheckMode mode = RouteCheckMode::Playing;
        bool testingLan = false;
        QQueue<Aurora::Discovery::StreamHost> remaining;
        std::optional<Aurora::Discovery::StreamHost> candidate;
        std::optional<Aurora::Discovery::StreamHost> best;
        aurora_route_survey_t survey{};
        quint64 lanProbe = 0;
        quint64 opening = 0;
        std::shared_ptr<aurora::tailscale::StreamLease> lease;
        std::unique_ptr<Aurora::Stream::StreamProcess> worker;
        QByteArray output;
    };
    QTimer routeQualityDelay;
    QTimer routeQualityDeadline;
    QTimer routeQualityBudget;
    std::optional<RouteQualityCheck> routeQuality;

    struct PairingAttempt
    {
        quint64 generation;
        Aurora::Pairing::RequestKind kind = Aurora::Pairing::RequestKind::Pair;
        quint64 exchange = 0;
        std::optional<QString> cancellation;
        bool renewingGrant = false;
        std::optional<Aurora::Session::SessionResult> interruptedPlayback;
    };
    std::unique_ptr<Aurora::Pairing::Client::TailnetExchange> pairingClient;
    std::optional<PairingAttempt> pairingAttempt;
    struct PublicIpv6Probe
    {
        quint64 exchange;
        QString peerId;
        QHostAddress tailnetAddress;
    };
    std::unique_ptr<Aurora::Pairing::Client::TailnetExchange> publicIpv6Client;
    std::optional<PublicIpv6Probe> publicIpv6Probe;
    QTimer publicIpv6ProbeTimer;
    QHash<QString, QHostAddress> publicIpv6Addresses;
    struct RouteCheck {
        QHostAddress tailnetAddress;
        QDeadlineTimer nextCheck{0};
        QByteArray hostPin;
        QByteArray grantInstance;
    };
    QHash<QString, RouteCheck> checkedPublicIpv6Peers;
    QTimer clientGrantRenewal;
    Aurora::Pairing::Client::ClientGrantCache clientGrantCache;
    QTimer connectionStatusRetry;
    std::unique_ptr<Aurora::Stream::StreamProcess> trustCheck;
    QTimer trustDeadline;
    struct DevicePowerAttempt
    {
        QUuid token;
        QString deviceId;
        aurora::tailscale::AccountIdentity account;
        int epoch;
        QString action;
        QQueue<Aurora::Discovery::StreamHost> routes;
        std::optional<Aurora::Discovery::StreamHost> selected;
        quint64 relayRequest = 0;
        quint64 check = 0;
        std::shared_ptr<aurora::tailscale::StreamLease> relay;
        quint64 exchange = 0;
        quint64 generation = 0;
        QHostAddress peerAddress;
        QByteArray pin;
        QPointer<Aurora::CompanionClient> client;
    };
    std::unique_ptr<Aurora::Pairing::Client::TailnetExchange> powerExchange;
    std::unique_ptr<Aurora::Stream::Control::Adapter> powerAdapter;
    QString powerRuntime;
    std::optional<DevicePowerAttempt> devicePower;
    struct WallpaperAttempt
    {
        QString deviceId;
        QString cachePath;
        int epoch;
        quint64 authorization;
        QQueue<Aurora::Discovery::StreamHost> routes;
        std::optional<Aurora::Discovery::StreamHost> selected;
        quint64 relayRequest = 0;
        quint64 check = 0;
        quint64 fetch = 0;
        std::shared_ptr<aurora::tailscale::StreamLease> relay;
        std::unique_ptr<QObject> leaseLifetime;
        QUuid playback;
    };
    std::unique_ptr<Aurora::Wallpaper::PreviewClient> wallpaperClient;
    QString wallpaperStream;
    // Connection setup and preview revalidation must never compete for one check slot.
    Aurora::Discovery::ServerInfo::Client wallpaperRoutes;
    QElapsedTimer wallpaperClock;
    QTimer wallpaperWake;
    Aurora::Wallpaper::PreviewSchedule wallpaperSchedule;
    bool stoppingWallpapers = false;
    std::optional<WallpaperAttempt> wallpaperAttempt;
    bool exitAfterSession = false;
};
