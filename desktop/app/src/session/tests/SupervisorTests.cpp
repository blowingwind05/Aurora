// SPDX-License-Identifier: GPL-3.0-only
#include "SessionSupervisor.h"
#include "DesktopPreferences.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

using namespace Aurora::Session;
using aurora::tailscale::EmbeddedStatusClient;
using aurora::tailscale::PresenceResult;
using aurora::tailscale::StatusError;

namespace {

constexpr quint64 generation = 18;
const QHostAddress peer(QStringLiteral("100.76.1.20"));
const QString hostId = QStringLiteral("f43a3fe0-27f6-46b3-8c38-758349e23db1");

SessionCandidate directCandidate()
{
    return {generation, hostId, "Synthetic session", DirectRoute{QHostAddress("192.0.2.17"), 48989}};
}

SessionCandidate embeddedCandidate()
{
    return {generation, hostId, "Synthetic relay", EmbeddedRoute{"peer", peer}};
}

struct Fixture
{
    QTemporaryDir temp;
    QString program;
    QString launched;
    QString privacyLog;
    QString exitPlayback;
    QString videoLog;
    QString videoReadyGate;
    QString safetyLog;

    Fixture()
    {
        program = temp.filePath("AuroraStream");
#ifdef Q_OS_WIN
        program += ".exe";
#endif
        launched = temp.filePath("playback-started");
        privacyLog = temp.filePath("privacy");
        exitPlayback = temp.filePath("exit-playback");
        videoLog = temp.filePath("video-log");
        videoReadyGate = temp.filePath("video-ready");
        safetyLog = temp.filePath("safety");
    }

    bool install(const QByteArray &mode = {}, const QByteArray &relay = {})
    {
        qputenv("AURORA_TEST_STREAM_LAUNCHED", QFile::encodeName(launched));
        qputenv("AURORA_TEST_STREAM_MODE", mode);
        qputenv("AURORA_TEST_STREAM_RELAY", relay);
        qputenv("AURORA_TEST_STREAM_HOST", hostId.toLatin1());
        qputenv("AURORA_TEST_STREAM_ENDPOINT", relay.isEmpty() ? QByteArray("192.0.2.17:48989") : "127.0.0.1:" + relay);
        qputenv("AURORA_TEST_PRIVACY_LOG", QFile::encodeName(privacyLog));
        qputenv("AURORA_TEST_PLAYBACK_EXIT", QFile::encodeName(exitPlayback));
        qputenv("AURORA_TEST_VIDEO_LOG", QFile::encodeName(videoLog));
        qputenv("AURORA_TEST_VIDEO_READY", QFile::encodeName(videoReadyGate));
        qputenv("AURORA_TEST_VIDEO_LOCK", QFile::encodeName(temp.filePath("video-lock")));
        qunsetenv("AURORA_TEST_PRIVACY_MODE");
        qunsetenv("AURORA_TEST_BITRATE_PENDING");
        qunsetenv("AURORA_TEST_BITRATE_REJECT");
        qunsetenv("AURORA_TEST_BITRATE_STATUS");
        qunsetenv("AURORA_TEST_PINNED_CONTROL");
        qunsetenv("AURORA_TEST_FORMATS");
        qunsetenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL");
        qunsetenv("AURORA_TEST_DISPLAY_RELEASE");
        qunsetenv("AURORA_TEST_STREAM_PIN");
        qputenv("AURORA_TEST_SAFETY_LOG", QFile::encodeName(safetyLog));
        qunsetenv("AURORA_TEST_SAFETY_MODE");
        qunsetenv("AURORA_TEST_AUDIO_GAIN_MODE");
        return temp.isValid() && QFile::copy(QStringLiteral(SESSION_FAKE_CHILD), program);
    }

#ifdef Q_OS_WIN
    QList<QByteArray> privacyRequests() const { return records(privacyLog); }
    QList<QByteArray> videoEvents() const { return records(videoLog); }
#endif

    static QList<QByteArray> records(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        const auto contents = file.readAll().trimmed();
        return contents.isEmpty() ? QList<QByteArray>() : contents.split('\n');
    }
};

PreparedSession preparedAt(const QSignalSpy &spy, int index = 0)
{
    return spy.at(index).at(0).value<PreparedSession>();
}

SessionResult outcome(const QSignalSpy &spy, int index = 0)
{
    return spy.at(index).at(2).value<SessionResult>();
}

QByteArray probe(char nonce)
{
    QByteArray packet(192, '\0');
    packet.replace(0, 17, "AURORA/PRESENCE/1");
    packet[17] = 1;
    packet[18] = nonce;
    return packet;
}

SessionView makeView(QWindow &owner)
{
    owner.resize(780, 480);
#ifdef Q_OS_WIN
    // StreamSurface needs a visible native owner. Keep the fixture out of
    // the taskbar and prevent it from intercepting desktop input.
    owner.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus |
                   Qt::WindowTransparentForInput);
    owner.setOpacity(0);
    owner.setPosition(GetSystemMetrics(SM_XVIRTUALSCREEN) - owner.width() - 100, 0);
#endif
    owner.show();
    SessionView view;
    view.owner = &owner;
    view.viewport = QRect(0, 44, 780, 436);
    return view;
}

#ifdef Q_OS_WIN
SessionPlaybackSettings picture(QString fps, bool quit = false)
{
    return {{{"fps", fps}, {"quit-after", quit ? "on" : "off"}}, {{"fps", fps}}};
}

SessionPlaybackSettings audioChange(const QString &layout)
{
    auto settings = picture("30");
    settings.launchOptions.insert("audio-config", layout);
    settings.sessionPreferences.insert("audio-config", layout);
    return settings;
}

SessionView pictureView(QWindow &owner, bool quit = false)
{
    auto view = makeView(owner);
    const auto settings = picture("30", quit);
    view.launchOptions = settings.launchOptions;
    view.sessionPreferences = settings.sessionPreferences;
    return view;
}

SessionControlRoute privacyRoute(const PreparedSession &prepared)
{
    using namespace Aurora::Discovery;
    const auto &route = prepared.route;
    const bool embedded = route.viaEmbeddedTailnet;
    const Endpoint worker{route.address, quint16(route.port)};
    const auto endpoint = embedded ? Endpoint{peer, BundledSunshinePort} : worker;
    StreamHost selected{endpoint, route.hostId, "Synthetic", embedded, false, false, true};
    return {selected, ServerInfo::CheckResult{ServerInfo::Status::Complete, selected},
        embedded ? std::optional<Endpoint>(worker) : std::nullopt};
}

bool privacyValue(const SessionSupervisor &session, bool enabled, bool writable = true)
{
    const auto setting = session.privacyScreen().toMap();
    return setting.contains("value") && setting.value("value").toBool() == enabled &&
        setting.value("writable").toBool() == writable;
}
#endif

} // namespace

class SupervisorTests final : public QObject
{
    Q_OBJECT

private slots:
    void displayCutoverAcceptsCommittedTargetAndChecksPendingGeneration();
    void videoFormatRequiresMatchingPresentationAndCommit();
    void sharedSafetyReplyAndRetryPolicy();
    void authorizationAndView();
    void relayStaysThroughWorkerExit();
    void cancelSentOpenDrainsItsLease();
    void invalidatedLeaseCannotBeAuthorized();
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    void routeHandoff_data();
    void routeHandoff();
    void macStartupWindow();
    void macStartupDismissed();
    void macFloatingBallPreference();
    void macPlaybackReconfiguration_data();
    void macPlaybackReconfiguration();
#endif
#ifdef Q_OS_WIN
    void unlockWakeAndInputAcknowledgments();
    void weakRouteObservationResets();
    void bitrateStatusReads_data();
    void bitrateStatusReads();
    void bitrateChangesWithoutRestarting_data();
    void bitrateChangesWithoutRestarting();
    void videoRestartsInSameWindowAndLease();
    void videoFormatWaitsForCommit_data();
    void videoFormatWaitsForCommit();
    void videoHdr();
    void videoChroma_data();
    void videoChroma();
    void combinedVideoChange_data();
    void combinedVideoChange();
    void videoRestoresPreviousSettings();
    void videoRespectsSafetyGuards_data();
    void videoRespectsSafetyGuards();
    void videoCancelDuringTeardown();
    void videoForcedOldWorkerCannotRestart();
    void videoLeaseRevokedBeforeReadiness();
    void rejectedAttachmentDoesNotFallBack();
    void transportLossCanResume_data();
    void transportLossCanResume();
    void unresponsiveWorkerIsReaped();
    void manualSafetyPlatform_data();
    void manualSafetyPlatform();
    void macHostLiveVideoAlongsideSafety_data();
    void macHostLiveVideoAlongsideSafety();
    void sessionSafetyReconcilesHostState();
    void audioGainCoalescesAndReconciles();
    void sessionSafetyFollowsLogicalConnection();
    void privacyTracksWorkerState();
    void privacyRetriesReadUntilConfirmed();
    void privacyUnsupportedIsCached();
    void privacySupportsScreensaverOnly();
    void privacyRequiresThePreparedRoute();
    void publicIpv6SessionControls_data();
    void publicIpv6SessionControls();
    void privacyStopsWithPlayback_data();
    void privacyStopsWithPlayback();
#endif
};

#ifdef Q_OS_WIN
void SupervisorTests::unlockWakeAndInputAcknowledgments()
{
    using namespace Aurora::StreamSession;
    Fixture fixture;
    QVERIFY(fixture.install("companion"));
    const QByteArray password = "fixture-password";
    qputenv("AURORA_TEST_WAKE_RECEIPT", QFile::encodeName(fixture.temp.filePath("wake")));
    qputenv("AURORA_TEST_UNLOCK_RECEIPT", QFile::encodeName(fixture.temp.filePath("input")));
    qputenv("AURORA_TEST_UNLOCK_PREFIX", UnlockInputPrefix);
    qputenv("AURORA_TEST_UNLOCK_DIGEST", QCryptographicHash::hash(password, QCryptographicHash::Sha256).toHex());

    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy wake(&session, &SessionSupervisor::unlockWakeAcknowledged);
    QSignalSpy input(&session, &SessionSupervisor::unlockInputAcknowledged);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE(prepared.size(), 1);
    QVERIFY(!session.sendUnlockWake());
    QVERIFY(!session.sendUnlockInput(password));
    QVERIFY(session.start({attempt, generation, {}, QByteArray(32, 'f')}, makeView(owner)));
    QTRY_COMPARE(session.phase(), SessionSupervisor::Phase::Streaming);

    QVERIFY(session.sendUnlockWake());
    QVERIFY(!session.sendUnlockWake());
    QVERIFY(!session.sendUnlockInput(password));
    QTRY_COMPARE(wake.size(), 1);
    QVERIFY(wake.first().first().toBool());
    QVERIFY(input.isEmpty());

    QVERIFY(session.sendUnlockWake());
    QTRY_COMPARE(wake.size(), 2);
    QVERIFY(!wake.last().first().toBool());
    QVERIFY(input.isEmpty());

    QVERIFY(session.sendUnlockInput(password));
    QVERIFY(!session.sendUnlockInput(password));
    QTRY_COMPARE(input.size(), 1);
    QVERIFY(input.first().first().toBool());
    QCOMPARE(wake.size(), 2);
    session.requestStop();
    QTRY_COMPARE(session.phase(), SessionSupervisor::Phase::Idle);
    QVERIFY(!session.sendUnlockWake());
}
#endif

void SupervisorTests::displayCutoverAcceptsCommittedTargetAndChecksPendingGeneration()
{
    using namespace AuroraDisplayControls;
    const QByteArray list = R"("canSelect":true,"canCreate":true,"displays":[
        {"id":10,"kind":"physical","name":"Main","ready":true,"removable":false},
        {"id":20,"kind":"virtual","name":"Virtual","ready":true,"removable":true}])";
    const auto old = snapshot(QByteArrayLiteral(R"({"status":"ok","activeDisplayId":10,)") + list + '}');
    const auto done = snapshot(QByteArrayLiteral(R"({"status":"ok","activeDisplayId":20,)") + list + '}');
    const auto pending = snapshot(QByteArrayLiteral(R"({"status":"pending","activeDisplayId":10,
        "pendingDisplayId":20,"switchGeneration":7,)") + list + '}');
    const auto frame = snapshot(QByteArrayLiteral(R"({"status":"pending","activeDisplayId":10,
        "pendingDisplayId":20,"switchGeneration":7,"firstFrame":0,)") + list + '}');

    QVERIFY(!old.isEmpty() && !done.isEmpty() && !pending.isEmpty() && !frame.isEmpty());
    PrivacyDisplayRefresh privacyRefresh;
    auto original = old;
    auto borrowed = snapshot(QByteArrayLiteral(R"({"status":"ok","activeDisplayId":20,"canCreate":false,
      "displays":[{"id":20,"name":"Stale output name","kind":"physical","ready":true,"removable":false}]})"));
    privacyRefresh.begin(QStringLiteral("10"), true);
    privacyRefresh.observe(original);
    QVERIFY(privacyRefresh.pending());
    privacyRefresh.observe(borrowed);
    QVERIFY(privacyRefresh.pending());
    privacyRefresh.observe(borrowed);
    QVERIFY(!privacyRefresh.pending());
    QCOMPARE(borrowed.value("displays").toList().front().toMap().value("kind").toString(), QStringLiteral("virtual"));
    QCOMPARE(borrowed.value("displays").toList().front().toMap().value("name").toString(), QStringLiteral("Aurora Virtual Display"));
    privacyRefresh.begin(QStringLiteral("20"), false);
    privacyRefresh.observe(borrowed);
    QVERIFY(privacyRefresh.pending());
    privacyRefresh.observe(original);
    QVERIFY(privacyRefresh.pending());
    privacyRefresh.observe(original);
    QVERIFY(!privacyRefresh.pending());
    DisplaySwitch switching;
    switching.begin(QStringLiteral("20"));
    QCOMPARE(switching.observe(done), SwitchProgress::Applied);
    switching.begin(QStringLiteral("20"));
    QCOMPARE(switching.observe({}), SwitchProgress::Poll);
    QCOMPARE(switching.observe(pending), SwitchProgress::Poll);
    QCOMPARE(switching.observe(frame), SwitchProgress::Present);
    QCOMPARE(switching.generation(), quint32(7));
    QCOMPARE(switching.firstFrame(), quint32(0));
    auto completedBeforePresentation = switching;
    QCOMPARE(completedBeforePresentation.observe(done), SwitchProgress::Applied);
    auto stale = frame;
    stale.insert(QStringLiteral("switchGeneration"), 6);
    QCOMPARE(switching.observe(stale), SwitchProgress::Uncertain);
    switching.presentationRequested();
    QCOMPARE(switching.observe(frame), SwitchProgress::Poll);
    QCOMPARE(switching.observe(old), SwitchProgress::Rejected);
    QCOMPARE(switching.observe(done), SwitchProgress::Applied);

    const auto invalid = QByteArrayLiteral(R"({"status":"pending","activeDisplayId":10,
        "pendingDisplayId":20,"switchGeneration":7,"firstFrame":4294967296,)") + list + '}';
    const auto unconfirmed = snapshot(invalid);
    QVERIFY(unconfirmed.value("switchUnconfirmed").toBool());
    QCOMPARE(unconfirmed.value("displays").toList().size(), 2);
    switching.begin(QStringLiteral("20"));
    QCOMPARE(switching.observe(unconfirmed), SwitchProgress::Poll);
    QCOMPARE(switching.generation(), quint32(0));
}

void SupervisorTests::videoFormatRequiresMatchingPresentationAndCommit()
{
    using namespace AuroraDisplayControls;
    const QByteArray display = R"("activeDisplayId":10,"canCreate":false,"displays":[
        {"id":10,"kind":"physical","name":"Main","ready":true,"removable":false,"width":3840,"height":2160}])";
    const auto parse = [&](const QByteArray &fields) {
        return snapshot('{' + fields + ',' + display + '}');
    };
    const auto legacy = parse(R"("status":"ok")");
    QVERIFY(!legacy.isEmpty() && !legacy.value(QStringLiteral("canConfigure")).toBool());
    const VideoFormat requested{2560, 1440, 144};
    DisplaySwitch switching;
    switching.begin(QStringLiteral("10"), requested);
    for (const auto &state : {
            parse(R"("status":"pending","pendingDisplayId":10,"switchGeneration":7)"),
            parse(R"("status":"pending","canConfigure":false,"pendingDisplayId":10,"switchGeneration":7,"firstFrame":0)"),
            parse(R"("status":"pending","canConfigure":true,"pendingDisplayId":10,"switchGeneration":0)"),
            parse(R"("status":"pending","canConfigure":true,"pendingDisplayId":20,"switchGeneration":7)")}) {
        QCOMPARE(state.value("activeDisplayId").toString(), QStringLiteral("10"));
        QVERIFY(state.value("switchUnconfirmed").toBool());
        QVERIFY(!state.value("canConfigure").toBool());
        QVERIFY(!state.contains("pendingDisplayId"));
        QCOMPARE(switching.observe(state), SwitchProgress::Poll);
        QCOMPARE(switching.generation(), quint32(0));
    }
    const auto pending = parse(R"("status":"pending","canConfigure":true,"pendingDisplayId":10,"switchGeneration":7)");
    const auto frame = parse(R"("status":"pending","canConfigure":true,"pendingDisplayId":10,"switchGeneration":7,"firstFrame":0)");
    const auto committedGeneration = parse(R"("status":"ok","canConfigure":true,"switchGeneration":7)");
    const auto committedFormat = parse(R"("status":"ok","canConfigure":true,"videoWidth":2560,"videoHeight":1440,"videoFps":144)");
    const auto alreadyCurrent = parse(R"("status":"ok","canConfigure":true,"displayId":10,"videoWidth":2560,"videoHeight":1440,"videoFps":144)");
    const auto wrongFormat = parse(R"("status":"ok","canConfigure":true,"switchGeneration":7,"videoWidth":1920,"videoHeight":1080,"videoFps":144)");
    auto wrongGeneration = committedGeneration;
    wrongGeneration.insert(QStringLiteral("switchGeneration"), 8);
    QVERIFY(!pending.isEmpty() && !frame.isEmpty() && !committedFormat.isEmpty());
    QVERIFY(requestedVideoFormat(QStringLiteral("host"), 60, requested) == (VideoFormat{2560, 1440, 60}));
    QVERIFY(activeDisplayVideoFormat(legacy, 60) == (VideoFormat{3840, 2160, 60}));

    QCOMPARE(switching.observe(parse(R"("status":"mode-unavailable","canConfigure":true)")), SwitchProgress::Unsupported);
    QCOMPARE(switching.observe(parse(R"("status":"busy","canConfigure":true)")), SwitchProgress::Rejected);
    QCOMPARE(switching.observe(committedFormat), SwitchProgress::Poll);
    QCOMPARE(switching.observe(alreadyCurrent), SwitchProgress::Poll);
    QCOMPARE(switching.observe(committedFormat, true), SwitchProgress::Poll);
    QCOMPARE(switching.observe(alreadyCurrent, true), SwitchProgress::Unsupported);
    QCOMPARE(switching.observe(pending), SwitchProgress::Poll);
    QCOMPARE(switching.observe(alreadyCurrent, true), SwitchProgress::Poll);
    QCOMPARE(switching.observe(frame), SwitchProgress::Present);
    switching.presentationRequested();
    QCOMPARE(switching.generation(), quint32(7));
    QCOMPARE(switching.firstFrame(), quint32(0));
    QCOMPARE(switching.observe(legacy), SwitchProgress::Poll);
    QCOMPARE(switching.observe(wrongGeneration), SwitchProgress::Uncertain);
    QCOMPARE(switching.observe(wrongFormat), SwitchProgress::Uncertain);
    QCOMPARE(switching.observe(committedGeneration), SwitchProgress::Poll);
    QCOMPARE(switching.observe(committedFormat), SwitchProgress::Applied);
}

void SupervisorTests::sharedSafetyReplyAndRetryPolicy()
{
    using namespace Aurora::StreamSession;
    const auto state = parseSafetyState("ok 0 1 0 1 1 1");
    QVERIFY(state && state->restoreAudio && state->muteAvailable && state->keepMutedAvailable &&
            state->lockAvailable && !state->muted && !state->lockOnEnd);
    QVERIFY(!parseSafetyState("ok 0 1 0 1 2 1"));
    QCOMPARE(parseCaptureGain("gain 0").value_or(-1), 0);
    QCOMPARE(parseCaptureGain("gain 100").value_or(-1), 100);
    QVERIFY(!parseCaptureGain("gain 01") && !parseCaptureGain("gain -0") && !parseCaptureGain("gain 101"));
    SafetyReadBackoff backoff;
    for (const auto delay : {350, 700, 1400, 2800, 4000, 4000})
        QCOMPARE(backoff.nextDelayMs(), delay);
    backoff.reset();
    for (const auto delay : {350, 700, 1400, 2800})
        QCOMPARE(backoff.nextRetryMs().value_or(-1), delay);
    QVERIFY(!backoff.nextRetryMs());
    backoff.reset();
    QCOMPARE(backoff.nextRetryMs().value_or(-1), 350);
}

#ifdef Q_OS_WIN
void SupervisorTests::weakRouteObservationResets()
{
    Fixture fixture;
    QVERIFY(fixture.install("quality-reset"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(session.networkPoorDurationMs() >= 120, 2000);

    QFile sampleGate(fixture.exitPlayback);
    QVERIFY(sampleGate.open(QIODevice::WriteOnly));
    sampleGate.close();
    QTRY_VERIFY_WITH_TIMEOUT(!session.networkPoor(), 2000);
    QCOMPARE(session.networkPoorDurationMs(), qint64(0));

    QElapsedTimer newWeakWindow;
    newWeakWindow.start();
    QVERIFY(sampleGate.remove());
    QTRY_VERIFY_WITH_TIMEOUT(session.networkPoorDurationMs() > 0, 2000);
    QVERIFY(session.networkPoorDurationMs() <= newWeakWindow.elapsed());

    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(session.networkPoorDurationMs(), qint64(0));
}
#endif

#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
void SupervisorTests::routeHandoff_data()
{
    QTest::addColumn<QByteArray>("mode");
    QTest::addColumn<bool>("pinned");
    QTest::newRow("clean") << QByteArray("route-switch-clean") << true;
    QTest::newRow("unbound") << QByteArray("route-switch-clean") << false;
#ifdef Q_OS_WIN
    QTest::newRow("explicit-cancel") << QByteArray("route-switch-cancel") << true;
    QTest::newRow("forced") << QByteArray("ignore-stop") << true;
#else
    QTest::newRow("privacy-veto") << QByteArray("route-switch-deny") << true;
    QTest::newRow("legacy") << QByteArray("route-switch-legacy") << true;
    QTest::newRow("unsolicited") << QByteArray("route-switch-unsolicited") << true;
#endif
}

void SupervisorTests::routeHandoff()
{
    QFETCH(QByteArray, mode);
    QFETCH(bool, pinned);
    Fixture fixture;
    QVERIFY(fixture.install(mode));
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy denied(&session, &SessionSupervisor::routeSwitchDenied);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    SessionView view;
#ifdef Q_OS_WIN
    QWindow owner;
    view = makeView(owner);
#endif
    QVERIFY(session.start({attempt, generation, {}, pinned ? QByteArray(32, 'f') : QByteArray{}}, view));
    if (mode == "route-switch-unsolicited") {
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QCOMPARE(outcome(finished).reason, SessionEnd::Exited);
        return;
    }
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);

    QVERIFY(!session.requestRouteSwitch(QUuid::createUuid()));
    if (!pinned || mode == "route-switch-legacy") {
        QVERIFY(!session.requestRouteSwitch(attempt));
        QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
        session.requestStop();
    } else {
        QVERIFY(session.requestRouteSwitch(attempt));
        QVERIFY(!session.requestRouteSwitch(attempt));
        if (mode == "route-switch-deny") {
            QTRY_COMPARE_WITH_TIMEOUT(denied.size(), 1, 3000);
            QCOMPARE(denied.at(0).at(0).toUuid(), attempt);
            QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
            QVERIFY(session.canChangeRoute());
            session.requestStop();
        } else if (mode == "route-switch-cancel") {
            session.requestStop();
        }
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 7500);
    const auto expected = mode == "ignore-stop" ? SessionEnd::WorkerStartFailed
        : pinned && mode == "route-switch-clean" ? SessionEnd::RouteSwitched
        : SessionEnd::Cancelled;
    QCOMPARE(outcome(finished).reason, expected);
    QCOMPARE(outcome(finished).forced, mode == "ignore-stop");
}

void SupervisorTests::macStartupWindow()
{
    Fixture fixture;
    QVERIFY(fixture.install("mac-startup"));
    SessionSupervisor session(fixture.program, nullptr, nullptr, Aurora::Stream::RuntimePlatform::MacOS);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy closed(&session, &SessionSupervisor::macStartupClosed);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QVERIFY(session.openMacWindow("Synthetic session"));
    session.showMacProgress("route");
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    session.showMacProgress("verify");
    QTRY_COMPARE_WITH_TIMEOUT(Fixture::records(fixture.videoLog).size(), 3, 3000);
    QVERIFY(!QFile::exists(fixture.launched));
    QVERIFY(session.start({attempt, generation, {}, QByteArray(32, 'f'), false, QString(32, 'a')}));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(Fixture::records(fixture.videoLog), QList<QByteArray>({"window", "route", "verify", "play"}));
    QCOMPARE(closed.size(), 0);
    QVERIFY(!QFile::exists(fixture.launched));
}

void SupervisorTests::macStartupDismissed()
{
    Fixture fixture;
    QVERIFY(fixture.install("mac-early-close"));
    SessionSupervisor session(fixture.program, nullptr, nullptr, Aurora::Stream::RuntimePlatform::MacOS);
    QSignalSpy closed(&session, &SessionSupervisor::macStartupClosed);
    QVERIFY(session.openMacWindow("Synthetic session"));
    QTRY_COMPARE_WITH_TIMEOUT(closed.size(), 1, 3000);
    QVERIFY(!closed.first().first().toBool());
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Idle);
    QVERIFY(!QFile::exists(fixture.launched));
}

void SupervisorTests::macFloatingBallPreference()
{
    Fixture fixture;
    QVERIFY(fixture.install("mac-floating-ball"));
    SessionSupervisor session(fixture.program, nullptr, nullptr, Aurora::Stream::RuntimePlatform::MacOS);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy settings(&session, &SessionSupervisor::preferenceChangeRequested);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    connect(&session, &SessionSupervisor::companionUiReady, &session, [&] {
        session.publishCompanionState({});
    });
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, {}, QByteArray(32, 'f'), false, QString(32, 'a')}));
    QTRY_COMPARE_WITH_TIMEOUT(settings.size(), 2, 3000);
    QCOMPARE(settings.first(), QVariantList({QString("fullscreen-floating-ball"), QString("off")}));
    QCOMPARE(settings.last(), QVariantList({QString("fullscreen-top-bar-reveal"), QString("off")}));

    session.setSystemKeyMode("never");
    session.setSystemKeyMode("bad\nvalue");
    session.setSystemKeyMode("fullscreen");
    session.setSystemKeyMode("always");
    const auto feedback = QStringLiteral("无法保存悬浮球设置。");
    session.publishCompanionState({{"fullScreenFloatingBall", false}, {"floatingBallFeedback", feedback},
        {"fullScreenTopBarReveal", false}, {"topBarRevealFeedback", "error"},
        {"autoUnlockMessage", QString(40, QChar(0x4e00))}, {"clipboardSyncMessage", QString(40, QChar(1))}});
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    const auto records = Fixture::records(fixture.videoLog);
    QCOMPARE(records.size(), 5);
    QCOMPARE(records.at(1), QByteArray("aurora-system-keys/1 never"));
    QCOMPARE(records.at(2), QByteArray("aurora-system-keys/1 fullscreen"));
    QCOMPARE(records.at(3), QByteArray("aurora-system-keys/1 always"));
    const auto initial = QJsonDocument::fromJson(records.first()).object();
    QCOMPARE(initial.value("fullScreenFloatingBall"), QJsonValue(true));
    QCOMPARE(initial.value("fullScreenTopBarReveal"), QJsonValue(true));
    QCOMPARE(initial.value("floatingBallFeedback"), QJsonValue(QString()));
    const auto updated = QJsonDocument::fromJson(records.last()).object();
    QCOMPARE(updated.value("fullScreenFloatingBall"), QJsonValue(false));
    QCOMPARE(updated.value("fullScreenTopBarReveal"), QJsonValue(false));
    QCOMPARE(updated.value("topBarRevealFeedback"), QJsonValue(QStringLiteral("error")));
    QCOMPARE(updated.value("floatingBallFeedback"), QJsonValue(feedback));
}

void SupervisorTests::macPlaybackReconfiguration_data()
{
    QTest::addColumn<QByteArray>("mode");
    QTest::newRow("surround-resume") << QByteArray("mac-reconfigure-clean");
    QTest::newRow("no-bitrate-resume") << QByteArray("mac-reconfigure-bitrate");
    QTest::newRow("legacy-host-speaker-resume") << QByteArray("mac-reconfigure-host-audio");
    QTest::newRow("privacy-denial") << QByteArray("mac-reconfigure-denied");
    QTest::newRow("parent-denial-before-stop") << QByteArray("mac-reconfigure-parent-denial");
    QTest::newRow("restore-original") << QByteArray("mac-reconfigure-rollback");
    QTest::newRow("legacy-worker") << QByteArray("mac-reconfigure-legacy");
    QTest::newRow("transport-loss-during-handoff") << QByteArray("mac-reconfigure-loss");
}

void SupervisorTests::macPlaybackReconfiguration()
{
    using Aurora::Preferences::SessionControlChange;
    using Aurora::Preferences::StreamPreferenceSnapshot;
    QFETCH(QByteArray, mode);
    Fixture fixture;
    QVERIFY(fixture.install(mode));
    SessionSupervisor session(fixture.program, nullptr, nullptr, Aurora::Stream::RuntimePlatform::MacOS);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy denied(&session, &SessionSupervisor::routeSwitchDenied);
    QSignalSpy settingsRequests(&session, &SessionSupervisor::playbackReconfigureRequested);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);

    StreamPreferenceSnapshot current;
    current.overrides = {{"audio-config", "stereo"}, {"bitrate", "20000"}};
    const auto playback = [](const StreamPreferenceSnapshot &selection) -> SessionPlaybackSettings {
        return {selection.launchOptions(), selection.sessionControlSnapshot()};
    };
    int savedInChild = 0;
    connect(&session, &SessionSupervisor::preferenceChangeRequested, this,
            [&](const QString &key, const QString &value) {
        const SessionControlChange change{key, value};
        if (!change.isValid())
            return;
        current.overrides.insert(key, value);
        session.synchronizePlaybackPreferences(playback(current), change.option);
        ++savedInChild;
    });
    int accepted = 0;
    connect(&session, &SessionSupervisor::playbackReconfigureRequested, this, [&](const QString &line) {
        const auto change = SessionControlChange::fromReconfigureLine(line);
        if (!change) {
            session.denyPlaybackReconfigure();
            return;
        }
        auto next = current;
        next.overrides.insert(change->option, change->value);
        auto requested = playback(next);
        if (mode == "mac-reconfigure-parent-denial")
            requested.launchOptions.insert("fps", QString(QChar::Null));
        if (session.reconfigureVideo(std::move(requested)))
            ++accepted;
        else
            session.denyPlaybackReconfigure();
    });

    SessionView view;
    view.launchOptions = playback(current).launchOptions;
    view.sessionPreferences = current.sessionControlSnapshot();
    const QByteArray pin(32, 'f');
    const QString sessionId(32, 'a');
    QVERIFY(session.start({attempt, generation, {}, pin, false, sessionId}, std::move(view)));
    QTRY_COMPARE_WITH_TIMEOUT(savedInChild, 2, 3000);
    const auto records = [&] { return Fixture::records(fixture.videoLog); };
    const auto prefix = QByteArray("|192.0.2.17:48989|Desktop|") + pin.toHex() + "|" + sessionId.toLatin1();
    const auto initial = "start|initial" + prefix + "|stereo|20000|normal|quiet-host";
    const auto denials = [&] { return Fixture::records(fixture.videoLog + ".denied").size(); };
    const bool legacy = mode == "mac-reconfigure-legacy";
    const bool parentDenial = mode == "mac-reconfigure-parent-denial";
    if (legacy || parentDenial || mode == "mac-reconfigure-bitrate") {
        QTRY_COMPARE_WITH_TIMEOUT(denials(), 2, 3000);
        QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
        QCOMPARE(settingsRequests.size(), legacy ? 0 : 2);
        QCOMPARE(accepted, 0);
        QVERIFY(!session.videoSettingsPending());
        QCOMPARE(records(), QList<QByteArray>{initial});
    } else if (mode == "mac-reconfigure-loss") {
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        QCOMPARE(outcome(finished).reason, SessionEnd::TransportLost);
        QVERIFY(outcome(finished).canResumeAfterLoss);
        QCOMPARE(accepted, 1);
        QCOMPARE(records(), QList<QByteArray>{initial});
        return;
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 4000);
        QCOMPARE(accepted, 1);
        QCOMPARE(settingsRequests.size(), 2); // Malformed current revision and the valid request.
        QTRY_COMPARE_WITH_TIMEOUT(denials(), 1, 3000);
        QCOMPARE(denied.size(), 0);
        QCOMPARE(finished.size(), 0);
        QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
        QVERIFY(!session.videoSettingsPending());

        auto expected = QList<QByteArray>{initial};
        const bool rollback = mode == "mac-reconfigure-rollback";
        const bool rejected = mode == "mac-reconfigure-denied";
        const bool bitrate = mode == "mac-reconfigure-bitrate";
        const bool hostAudio = mode == "mac-reconfigure-host-audio";
        const auto surround = !bitrate && !hostAudio;
        if (!rejected) {
            expected.append("start|resume" + prefix + "|" + (surround ? "5.1-surround" : "stereo") +
                            (bitrate ? "|16000|swap|" : "|18000|swap|") + (hostAudio ? "local-audio" : "quiet-host"));
        }
        if (rollback)
            expected.append("start|resume" + prefix + "|stereo|18000|swap|quiet-host");
        QCOMPARE(records(), expected);
        QCOMPARE(applied.first().first().toBool(), !rollback && !rejected);
        QCOMPARE(session.videoSettings().value("audio-config").toString(),
                 surround && !rollback && !rejected ? QString("5.1-surround") : QString("stereo"));
        QCOMPARE(session.videoSettings().value("bitrate").toString(), bitrate ? QString("16000") : QString("18000"));
        QCOMPARE(session.videoSettings().value("audio-on-host").toString(), hostAudio ? QString("on") : QString("off"));
        QVERIFY(session.canChangeRoute());
    }

    QVERIFY(session.cancel(attempt));
    // The synthetic Mac worker has no Cocoa window to receive the platform close signal.
    QFile exitGate(fixture.exitPlayback);
    QVERIFY(exitGate.open(QIODevice::WriteOnly));
    exitGate.close();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QVERIFY(!outcome(finished).forced);
}
#endif

void SupervisorTests::authorizationAndView()
{
    Fixture fixture;
    QVERIFY(fixture.install("fullscreen"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QVERIFY(!attempt.isNull());
    QVERIFY(session.prepare(directCandidate()).isNull());
    QVERIFY(!session.start({attempt, generation}));
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    QCOMPARE(preparedAt(prepared).attempt, attempt);
    QCOMPARE(preparedAt(prepared).generation, generation);
    QCOMPARE(preparedAt(prepared).route.address, QHostAddress("192.0.2.17"));
    QCOMPARE(preparedAt(prepared).executable, fixture.program);
    QVERIFY(!QFile::exists(fixture.launched));
    QVERIFY(!session.start({QUuid::createUuid(), generation}));
    QVERIFY(!session.start({attempt, generation + 1}));
    QVERIFY(!session.cancel(QUuid::createUuid()));

#ifdef Q_OS_WIN
    const auto view = makeView(owner);
    owner.setWindowState(Qt::WindowMaximized);
    QSignalSpy reveals(&session, &SessionSupervisor::topBarRevealRequested);
    QSignalSpy sizes(&session, &SessionSupervisor::clientPixelSizeChanged);
    QSignalSpy initialSize(&session, &SessionSupervisor::initialVideoSize);
    QSignalSpy settings(&session, &SessionSupervisor::preferenceChangeRequested);
    QVERIFY(session.start({attempt, generation}, view));
    QVERIFY(!session.start({attempt, generation}, view));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    QVERIFY(session.videoReady());
    QTRY_COMPARE_WITH_TIMEOUT(session.connectionMetrics().value("latency").toString(), QString("30 ms"), 2000);
    QCOMPARE(session.connectionMetrics().value("codec").toString(), QString("HEVC"));
    QCOMPARE(initialSize.size(), 1);
    QCOMPARE(initialSize.first().first().toSize(), QSize(1920, 1080));
    QVERIFY(session.networkPoor());
    QTRY_VERIFY_WITH_TIMEOUT(session.fullScreen(), 2000);
    QTRY_COMPARE(reveals.size(), 1);
    session.setFullScreen(false);
    QVERIFY(settings.isEmpty());
    QTRY_COMPARE(owner.windowState(), Qt::WindowMaximized);
    session.setViewport(QRect(0, 44, 540, 310), false);
    QTRY_VERIFY(!sizes.isEmpty() && sizes.last().at(0).value<QSize>().width() == qRound(540 * owner.devicePixelRatio()));
    QVERIFY(!owner.close()); // handled as a graceful worker stop while the HWND is kept alive
    QVERIFY(!owner.isVisible()); // cleanup can continue without exposing an empty window
#else
    QSignalSpy settings(&session, &SessionSupervisor::preferenceChangeRequested);
    QVERIFY(session.start({attempt, generation}));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Standalone, 3000);
    QVERIFY(!session.videoReady());
    QTRY_COMPARE(settings.size(), 1);
    QCOMPARE(settings.first().first().toString(), QString("resolution"));
    QCOMPARE(settings.first().at(1).toString(), QString("1920x1080"));
    session.requestStop();
#endif
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3500);
    QCOMPARE(finished.first().at(0).toUuid(), attempt);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QVERIFY(!outcome(finished).forced);
    QVERIFY(QFile::exists(fixture.launched));
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Idle);
    QVERIFY(!session.start({attempt, generation}));
    const auto retry = session.prepare(directCandidate());
    QVERIFY(!retry.isNull() && retry != attempt);
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 2, 5000);
    QVERIFY(!session.start({attempt, generation}));
    QVERIFY(session.cancel(retry));
    QCOMPARE(finished.size(), 2);
}

void SupervisorTests::relayStaysThroughWorkerExit()
{
    Fixture fixture;
    QVERIFY(fixture.install("play", "55011"));
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE), fixture.temp.filePath("rpc-session"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy closed(&tailnet, &EmbeddedStatusClient::closeFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);

    QWindow owner;
    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    bool closedBeforeExit = false;
    connect(&tailnet, &EmbeddedStatusClient::closeFinished, &session, [&] {
        closedBeforeExit = finished.isEmpty();
    });
    const auto attempt = session.prepare(embeddedCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    const auto route = preparedAt(prepared).route;
    QCOMPARE(route.address, QHostAddress(QHostAddress::LocalHost));
    QCOMPARE(route.port, 55011);
    QCOMPARE(route.hostId, hostId);
    QVERIFY(route.viaEmbeddedTailnet);
    QVERIFY(!QFile::exists(fixture.launched));
    QVERIFY(closed.isEmpty());

#ifdef Q_OS_WIN
    QVERIFY(session.start({attempt, generation}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
#else
    QVERIFY(session.start({attempt, generation}));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Standalone, 3000);
#endif
    QVERIFY(closed.isEmpty());
    session.requestStop();
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Stopping);
    QVERIFY(closed.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3500);
    QTRY_COMPARE_WITH_TIMEOUT(closed.size(), 1, 2000);
    QCOMPARE(closed.first().at(2).value<StatusError>(), StatusError::None);
    QVERIFY(!closedBeforeExit);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QVERIFY(!outcome(finished).forced);
}

void SupervisorTests::cancelSentOpenDrainsItsLease()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE), fixture.temp.filePath("rpc-cancel"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy presence(&tailnet, &EmbeddedStatusClient::presenceFinished);
    QSignalSpy closed(&tailnet, &EmbeddedStatusClient::closeFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);

    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QVERIFY(tailnet.requestPresence(generation, "peer", peer, probe('a')));
    const auto attempt = session.prepare(embeddedCandidate());
    // The fixture sends the first presence reply only after it has read the open.
    QTRY_COMPARE_WITH_TIMEOUT(presence.size(), 1, 2000);
    QCOMPARE(presence.first().at(2).value<PresenceResult>().error, StatusError::None);
    QCOMPARE(session.phase(), SessionSupervisor::Phase::OpeningRelay);
    QVERIFY(session.cancel(attempt));
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Stopping);
    QVERIFY(finished.isEmpty());
    QVERIFY(session.prepare(directCandidate()).isNull());
    QVERIFY(tailnet.requestPresence(generation, "peer", peer, probe('b')));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(closed.size(), 1, 2000);
    QCOMPARE(closed.first().at(2).value<StatusError>(), StatusError::None);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QVERIFY(!session.start({attempt, generation}));
    QVERIFY(prepared.isEmpty());
    QVERIFY(!QFile::exists(fixture.launched));
}

void SupervisorTests::invalidatedLeaseCannotBeAuthorized()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE), fixture.temp.filePath("rpc-close-fault"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy opened(&tailnet, &EmbeddedStatusClient::openFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);
    QVERIFY(tailnet.requestOpen(generation, "peer", peer));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 2000);
    auto other = opened.takeFirst().at(2).value<aurora::tailscale::OpenResult>().lease;
    QVERIFY(other && other->isValid());

    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(embeddedCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    QVERIFY(other->close()); // the fake helper fails this close and invalidates both leases
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::RelayLost);
    QVERIFY(!session.start({attempt, generation}));
    QVERIFY(!QFile::exists(fixture.launched));
}

#ifdef Q_OS_WIN
void SupervisorTests::bitrateStatusReads_data()
{
    QTest::addColumn<QByteArray>("firstReply");
    QTest::newRow("temporary failure") << QByteArray("unavailable");
    QTest::newRow("unsupported") << QByteArray("unsupported");
}

void SupervisorTests::bitrateStatusReads()
{
    QFETCH(QByteArray, firstReply);
    Fixture fixture;
    QVERIFY(fixture.install("play"));
    qputenv("AURORA_TEST_BITRATE_STATUS", firstReply);
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared))}, pictureView(owner)));
    const auto reads = [&] { return Fixture::records(fixture.privacyLog + QStringLiteral(".bitrate-reads")).size(); };

    QTRY_COMPARE_WITH_TIMEOUT(reads(), 1, 3000);
    if (firstReply == "unavailable") {
        qunsetenv("AURORA_TEST_BITRATE_STATUS");
        QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 4000);
    } else {
        // Cache an unsupported endpoint only after a second negative reply.
        QTRY_COMPARE_WITH_TIMEOUT(reads(), 2, 4000);
    }
    for (int repeat = 0; repeat < 3; ++repeat) {
        session.refreshVideoBitrate();
        QTest::qWait(200);
    }
    QCOMPARE(reads(), 2);
    QCOMPARE(session.videoSettings().value("liveBitrateMaximum").toInt(), firstReply == "unavailable" ? 25000 : 0);
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::bitrateChangesWithoutRestarting_data()
{
    QTest::addColumn<bool>("pendingResult");
    QTest::newRow("confirmed") << false;
    QTest::newRow("late-confirmation") << true;
}

void SupervisorTests::bitrateChangesWithoutRestarting()
{
    QFETCH(bool, pendingResult);
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    if (pendingResult)
        qputenv("AURORA_TEST_BITRATE_PENDING", "1");
    // Playback readiness now starts a background status read. Keep it unconfirmed
    // until the fixture has exercised a change with an unknown encoder ceiling.
    qputenv("AURORA_TEST_BITRATE_STATUS", "unavailable");
    qputenv("AURORA_TEST_AUDIO_GAIN_MODE", "enabled");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    auto view = pictureView(owner, true);
    view.sessionPreferences.insert("bitrate", "20000");
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), QByteArray(32, 'f'), false,
                           QString(32, 'a')}, std::move(view)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    const auto window = owner.winId();

    auto replacement = picture("30", true);
    replacement.sessionPreferences.insert("bitrate", "15000");
    QVERIFY(!session.reconfigureVideo(replacement));
    qunsetenv("AURORA_TEST_BITRATE_STATUS");
    QVERIFY(session.videoReady());
    QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("available").toBool(), 3000);
    session.requestAudioGain(64);
    const bool accepted = session.reconfigureVideo(replacement, "bitrate");
    QVERIFY2(accepted, qPrintable(session.videoSettingsMessage()));
    const auto pending = session.controlState();
    QCOMPARE(pending.value("pendingPreferences").toMap().value("bitrate").toInt(), 15000);
    QCOMPARE(pending.value("preferences").toMap().value("bitrate").toInt(), 20000);
    QVERIFY(pending.value("videoSettingsMessage").toString().isEmpty());
    QVERIFY(session.videoReady());
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 4000);
    QVERIFY(applied.first().first().toBool());
    QCOMPARE(applied.first().at(1).toUuid(), attempt);
    QVERIFY(session.controlState().value("pendingPreferences").toMap().isEmpty());
    QVERIFY(session.controlState().value("bitrateError").toString().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("bitrate").toString(), QString("15000"), 4000);
    QCOMPARE(applied.size(), 1);
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
    QCOMPARE(owner.winId(), window);
    QVERIFY(session.videoReady());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::videoFormatWaitsForCommit_data()
{
    QTest::addColumn<QByteArray>("replyMode");
    QTest::addColumn<bool>("usePairedPlaybackControl");
    QTest::addColumn<QByteArray>("releaseMode");
    QTest::newRow("keep-worker-after-exact-commit") << QByteArray() << false << QByteArray();
    QTest::newRow("keep-presented-size-at-actual-fps") << QByteArray("wrong-fps") << false << QByteArray();
    QTest::newRow("retain-worker-if-no-format-boundary") << QByteArray("already-current") << false << QByteArray();
    QTest::newRow("retain-worker-above-live-bitrate-limit") << QByteArray("over-limit") << false << QByteArray();
    QTest::newRow("reuse-playback-worker-for-display-control") << QByteArray() << true << QByteArray();
    QTest::newRow("keep-player-after-release-denied") << QByteArray() << false << QByteArray("deny");
    QTest::newRow("keep-player-after-release-timeout") << QByteArray() << false << QByteArray("timeout");
}

void SupervisorTests::videoFormatWaitsForCommit()
{
    QFETCH(QByteArray, replyMode);
    QFETCH(bool, usePairedPlaybackControl);
    QFETCH(QByteArray, releaseMode);
    const bool alreadyCurrent = replyMode == "already-current";
    const bool changeBitrate = replyMode == "over-limit";
    const bool appliedFormat = !alreadyCurrent && releaseMode.isEmpty();
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    qputenv("AURORA_TEST_DISPLAY_RELEASE", releaseMode);
    if (usePairedPlaybackControl)
        qputenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL", "1");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    auto view = pictureView(owner);
    view.sessionPreferences.insert("resolution", "1920x1080");
    view.sessionPreferences.insert("bitrate", "20000");
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), QByteArray(32, 'f')},
                          std::move(view)));
    QTRY_VERIFY_WITH_TIMEOUT(session.displayState().value("canConfigure").toBool(), 4000);
    QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 4000);
    const auto window = owner.winId();
    auto replacement = picture("144");
    replacement.sessionPreferences.insert("resolution", "2560x1440");
    // The fixture's live ceiling is 25 Mbps. Reject a combined change above it.
    replacement.sessionPreferences.insert("bitrate", changeBitrate ? "45000" : "20000");
    if (changeBitrate) {
        replacement.launchOptions = QJsonObject{{"fps", "144"}, {"bitrate", "45000"}};
    }
    QFile gate(fixture.videoReadyGate);
    const auto deliverHostReply = [&] {
        if (!gate.open(QIODevice::WriteOnly))
            return false;
        const bool written = gate.write(replyMode) == replyMode.size();
        gate.close();
        return written;
    };
    if (alreadyCurrent)
        QVERIFY(deliverHostReply());
    if (changeBitrate) {
        QVERIFY(!session.reconfigureVideo(replacement, "resolution"));
        QVERIFY(!session.videoSettingsMessage().isEmpty());
        QCOMPARE(session.videoSettings().value("bitrate").toInt(), 20000);
        QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
        session.requestStop();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
        return;
    }
    QVERIFY2(session.reconfigureVideo(replacement, "resolution"), qPrintable(session.videoSettingsMessage()));
    if (!alreadyCurrent) {
        QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("present 30"), 4000);
        QVERIFY(applied.isEmpty());
        QVERIFY(!fixture.videoEvents().contains("release 30"));
        QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
        QVERIFY(deliverHostReply());
    }
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 6000);
    QCOMPARE(applied.first().first().toBool(), appliedFormat);
    if (alreadyCurrent) {
        const auto events = fixture.videoEvents();
        QVERIFY(QFile::exists(fixture.videoReadyGate + ".configured"));
        QCOMPARE(events.count("exit 30"), 0);
        QCOMPARE(events.count("start 144"), 0);
        QVERIFY(!events.contains("present 30"));
        QVERIFY(!events.contains("overlap 144"));
    } else {
        QList<QByteArray> events{"start 30", "ready 30", "pause 30", "prepare 30", "present 30"};
        events.append("release 30");
        if (!appliedFormat) {
            events.append("release 30");
            QVERIFY(finished.isEmpty());
            QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
            QVERIFY(session.videoReady());
            QVERIFY(!session.displayState().value("canConfigure").toBool());
            QVERIFY(!session.requestDisplay("select", "10"));
        }
        QTRY_COMPARE_WITH_TIMEOUT(fixture.videoEvents(), events, 2000);
    }
    QCOMPARE(session.videoSettings().value("fps").toString(),
             QString(replyMode == "wrong-fps" ? "120" : appliedFormat ? "144" : "30"));
    QCOMPARE(session.videoSettings().value("resolution").toString(), QString(appliedFormat ? "2560x1440" : "1920x1080"));
    QCOMPARE(session.videoSettings().value("bitrate").toString(), QString("20000"));
    QCOMPARE(owner.winId(), window);
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::videoHdr()
{
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    qputenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL", "1");
    qputenv("AURORA_TEST_FORMATS", "1");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    auto view = pictureView(owner);
    view.sessionPreferences.insert("hdr", "off");
    view.sessionPreferences.insert("chroma", "420");
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), QByteArray(32, 'f')},
                          std::move(view)));
    QTRY_VERIFY_WITH_TIMEOUT(session.controlState().value("canConfigureHdr").toBool(), 4000);
    QVERIFY(!session.controlState().value("canConfigureChroma").toBool());
    auto requested = picture("30");
    requested.sessionPreferences.insert("hdr", "on");
    requested.sessionPreferences.insert("chroma", "420");
    QVERIFY(session.reconfigureVideo(requested, "hdr"));
    QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("present 30"), 4000);
    QVERIFY(applied.isEmpty());
    QCOMPARE(session.videoSettings().value("hdr").toString(), QString("off"));
    QFile gate(fixture.videoReadyGate);
    QVERIFY(gate.open(QIODevice::WriteOnly));
    gate.close();
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 4000);
    QVERIFY(applied.first().first().toBool());
    QCOMPARE(session.videoSettings().value("hdr").toString(), QString("on"));
    QCOMPARE(session.videoSettings().value("videoFormat").toUInt(), 512u);
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "pause 30", "prepare 30",
                                                     "present 30", "release 30"}));
    QVERIFY(finished.isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::videoChroma_data()
{
    QTest::addColumn<bool>("decoder");
    QTest::addColumn<bool>("saved");
    QTest::newRow("missing-decoder") << false << true;
    QTest::newRow("apply-after-playback") << true << true;
    QTest::newRow("manual") << true << false;
}

void SupervisorTests::videoChroma()
{
    QFETCH(bool, decoder);
    QFETCH(bool, saved);
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    if (decoder)
        qputenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL", "1");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    auto view = pictureView(owner);
    view.sessionPreferences.insert("chroma", saved ? "444" : "420");
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), QByteArray(32, 'f')},
                          std::move(view)));
    const auto value = [&] {
        return session.controlState().value("preferences").toMap().value("chroma").toString();
    };
    QTRY_COMPARE_WITH_TIMEOUT(value(), QStringLiteral("420"), 4000);
    auto requested = picture("30");
    requested.sessionPreferences.insert("chroma", "444");
    if (!decoder) {
        QVERIFY(session.displayState().value("canConfigureChroma").toBool());
        QVERIFY(!session.controlState().value("canConfigureChroma").toBool());
        QVERIFY(!session.reconfigureVideo(requested, "chroma"));
        QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
    } else {
        if (!saved) {
            QVERIFY(session.controlState().value("canConfigureChroma").toBool());
            QVERIFY(session.reconfigureVideo(requested, "chroma"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("present 30"), 4000);
        QVERIFY(applied.isEmpty());
        QCOMPARE(value(), QStringLiteral("420"));
        QCOMPARE(session.controlState().value("pendingPreferences").toMap().value("chroma").toString(),
                 QStringLiteral("444"));
        QFile gate(fixture.videoReadyGate);
        QVERIFY(gate.open(QIODevice::WriteOnly));
        gate.close();
        QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 4000);
        QVERIFY(applied.first().first().toBool());
        QCOMPARE(value(), QStringLiteral("444"));
        QCOMPARE(session.displayState().value("videoChroma").toInt(), 444);
        QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "pause 30", "prepare 30",
                                                         "present 30", "release 30"}));
    }
    QVERIFY(finished.isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::combinedVideoChange_data()
{
    QTest::addColumn<QByteArray>("mode");
    QTest::newRow("format-then-bitrate") << QByteArray("applied");
    QTest::newRow("wait-for-bitrate-readback") << QByteArray("pending");
    QTest::newRow("retain-format-after-bitrate-rejection") << QByteArray("rejected");
    QTest::newRow("continue-bitrate-after-fps-clamp") << QByteArray("wrong-fps");
    QTest::newRow("cancel-during-bitrate-readback") << QByteArray("cancel");
}

void SupervisorTests::combinedVideoChange()
{
    QFETCH(QByteArray, mode);
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    if (mode == "pending" || mode == "cancel")
        qputenv("AURORA_TEST_BITRATE_PENDING", "1");
    if (mode == "rejected")
        qputenv("AURORA_TEST_BITRATE_REJECT", "1");

    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    auto view = pictureView(owner);
    view.sessionPreferences.insert("resolution", "1920x1080");
    view.sessionPreferences.insert("bitrate", "20000");
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), QByteArray(32, 'f')},
                          std::move(view)));
    QTRY_VERIFY_WITH_TIMEOUT(session.displayState().value("canConfigure").toBool(), 4000);
    QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 4000);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 4000);

    SessionPlaybackSettings replacement{
        {{"fps", "144"}, {"resolution", "2560x1440"}, {"bitrate", "15000"}},
        {{"fps", "144"}, {"resolution", "2560x1440"}, {"bitrate", "15000"}}};
    QVERIFY(session.reconfigureVideo(replacement, "resolution"));
    QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("present 30"), 4000);
    QVERIFY(!fixture.videoEvents().contains("bitrate 15000"));
    QVERIFY(applied.isEmpty());
    QCOMPARE(session.controlState().value("pendingPreferences").toMap().value("bitrate").toInt(), 15000);
    QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
    QFile gate(fixture.videoReadyGate);
    QVERIFY(gate.open(QIODevice::WriteOnly));
    QCOMPARE(gate.write(mode), mode.size());
    gate.close();

    if (mode == "pending" || mode == "cancel") {
        QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("bitrate 15000"), 4000);
        QVERIFY(applied.isEmpty());
        QVERIFY(!session.reconfigureVideo(replacement));
        QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
        QCOMPARE(session.videoSettings().value("bitrate").toString(), QString("20000"));
        if (mode == "cancel") {
            session.requestStop();
            QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
            QCOMPARE(applied.size(), 1);
            QVERIFY(!applied.first().first().toBool());
            QVERIFY(!fixture.videoEvents().contains("start 144"));
            return;
        }
    }
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 6000);
    QVERIFY(applied.first().first().toBool());
    QList<QByteArray> events{"start 30", "ready 30", "pause 30", "prepare 30", "present 30"};
    events.append({"release 30", "bitrate 15000"});
    QCOMPARE(fixture.videoEvents(), events);
    if (mode == "rejected")
        QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 3000);
    QCOMPARE(session.videoSettings().value("fps").toString(), mode == "wrong-fps" ? QString("120") : QString("144"));
    QCOMPARE(session.videoSettings().value("bitrate").toString(), mode != "rejected" ? QString("15000") : QString("20000"));
    QVERIFY(!session.videoSettingsPending());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(applied.size(), 1);
}

void SupervisorTests::videoRestartsInSameWindowAndLease()
{
    Fixture fixture;
    QVERIFY(fixture.install("video", "55011"));
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE), fixture.temp.filePath("rpc-session"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy opened(&tailnet, &EmbeddedStatusClient::openFinished);
    QSignalSpy closed(&tailnet, &EmbeddedStatusClient::closeFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);

    QWindow owner;
    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy requested(&session, &SessionSupervisor::videoSettingRequested);
    session.requestVideoSetting("fps", "120");
    QVERIFY(requested.isEmpty());
    const auto attempt = session.prepare(embeddedCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    QVERIFY(session.start({attempt, generation}, pictureView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    const auto window = owner.winId();
    session.setFullScreen(true);
    QTRY_VERIFY(session.fullScreen());
    QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
    session.requestVideoSetting("fps", "120");
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.first(), QVariantList({QString("fps"), QString("120")}));

    QVERIFY(session.reconfigureVideo(audioChange("5.1-surround"), "audio-config"));
    QVERIFY(session.videoSettingsPending());
    QVERIFY(!session.videoReady());
    QVERIFY(!session.reconfigureVideo(picture("60")));
    QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("start 5.1-surround"), 3000);
    QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
    QVERIFY(applied.isEmpty());
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "exit 30", "start 5.1-surround"}));
    QFile releaseReady(fixture.videoReadyGate);
    QVERIFY(releaseReady.open(QIODevice::WriteOnly));
    releaseReady.close();
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 3000);
    QCOMPARE(applied.first().first().toBool(), true);
    QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
    QCOMPARE(session.videoSettings().value("audio-config").toString(), QString("5.1-surround"));
    QVERIFY(session.videoReady());
    QVERIFY(!session.videoSettingsPending());
    QCOMPARE(owner.winId(), window);
    QVERIFY(session.fullScreen());
    QCOMPARE(opened.size(), 1);
    QVERIFY(closed.isEmpty());
    QVERIFY(finished.isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(closed.size(), 1, 2000);
}

void SupervisorTests::videoRestoresPreviousSettings()
{
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, pictureView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    const auto window = owner.winId();
    QVERIFY(session.reconfigureVideo(audioChange("7.1-surround"), "audio-config"));
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 4000);
    QCOMPARE(applied.first().first().toBool(), false);
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "exit 30",
        "start 7.1-surround", "failed 7.1-surround", "start 30", "ready 30"}));
    QCOMPARE(session.videoSettings().value("fps").toString(), QString("30"));
    QVERIFY(session.videoReady());
    QVERIFY(!session.videoSettingsPending());
    QVERIFY(!session.videoSettingsMessage().isEmpty());
    QCOMPARE(owner.winId(), window);
    QVERIFY(finished.isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::videoRespectsSafetyGuards_data()
{
    QTest::addColumn<QString>("guard");
    QTest::newRow("privacy-on") << QString("privacy");
    QTest::newRow("quit-current") << QString("quit-current");
    QTest::newRow("quit-replacement") << QString("quit-replacement");
}

void SupervisorTests::videoRespectsSafetyGuards()
{
    QFETCH(QString, guard);
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    const auto privacy = guard == "privacy"
        ? std::optional<SessionControlRoute>(privacyRoute(preparedAt(prepared))) : std::nullopt;
    QVERIFY(session.start({attempt, generation, privacy}, pictureView(owner, guard == "quit-current")));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    if (privacy) {
        QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
        session.setPrivacyScreen(true);
        QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, true), 3000);
    }
    // Editing the next launch must not change the running worker's quit policy.
    session.synchronizePlaybackPreferences(picture("30", guard != "quit-current"), "quit-after");
    QCOMPARE(session.canChangeRoute(), guard != "quit-current");
    if (privacy) {
        auto replacement = audioChange("stereo");
        replacement.sessionPreferences.insert("privacy-mode", "screensaver");
        QVERIFY(session.reconfigureVideo(replacement));
        QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 6000);
        QVERIFY(applied.first().first().toBool());
        QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, true), 3000);
        QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "exit 30", "start stereo", "ready stereo"}));
        QVERIFY(fixture.privacyRequests().last().startsWith("on "));
    } else {
        QVERIFY(!session.reconfigureVideo(picture("120", guard == "quit-replacement")));
        QVERIFY(!session.videoSettingsPending());
        QVERIFY(!session.videoSettingsMessage().isEmpty());
        QVERIFY(applied.isEmpty());
        QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
    }
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::videoCancelDuringTeardown()
{
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, pictureView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    QVERIFY(!session.reconfigureVideo(picture("120"), "fps"));
    QVERIFY(!session.reconfigureVideo(picture("120")));
    QVERIFY(!session.videoSettingsMessage().isEmpty());
    QVERIFY(session.videoReady());
    QVERIFY(applied.isEmpty());
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
    QVERIFY(session.reconfigureVideo(audioChange("5.1-surround"), "audio-config"));
    QVERIFY(session.cancel(attempt));
    QVERIFY(!owner.isVisible());
    QVERIFY(!session.videoSettingsPending());
    QVERIFY(session.controlState().value("pendingPreferences").toMap().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QCOMPARE(applied.size(), 1);
    QCOMPARE(applied.first().first().toBool(), false);
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "exit 30"}));
    QVERIFY(!session.start({attempt, generation}));
}

void SupervisorTests::videoForcedOldWorkerCannotRestart()
{
    Fixture fixture;
    QVERIFY(fixture.install("video-ignore-stop"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, pictureView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    QVERIFY(session.reconfigureVideo(audioChange("5.1-surround"), "audio-config"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 9000);
    QCOMPARE(outcome(finished).reason, SessionEnd::WorkerStartFailed);
    QVERIFY(outcome(finished).forced);
    QCOMPARE(applied.size(), 1);
    QCOMPARE(applied.first().first().toBool(), false);
    QCOMPARE(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30"}));
}

void SupervisorTests::videoLeaseRevokedBeforeReadiness()
{
    Fixture fixture;
    // The first open is the other lease used to trigger the fixture fault.
    QVERIFY(fixture.install("video", "55012"));
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE), fixture.temp.filePath("rpc-close-fault"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy opened(&tailnet, &EmbeddedStatusClient::openFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);
    QVERIFY(tailnet.requestOpen(generation, "peer", peer));
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 2000);
    auto other = opened.first().at(2).value<aurora::tailscale::OpenResult>().lease;
    QVERIFY(other && other->isValid());

    QWindow owner;
    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(embeddedCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, pictureView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    QVERIFY(session.reconfigureVideo(audioChange("5.1-surround"), "audio-config"));
    QTRY_VERIFY_WITH_TIMEOUT(fixture.videoEvents().contains("start 5.1-surround"), 3000);
    QVERIFY(other->close());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 4000);
    QCOMPARE(outcome(finished).reason, SessionEnd::RelayLost);
    QCOMPARE(applied.size(), 1);
    QCOMPARE(applied.first().first().toBool(), false);
    QCOMPARE(fixture.videoEvents().count("start 30"), 1);
}

void SupervisorTests::rejectedAttachmentDoesNotFallBack()
{
    Fixture fixture;
    QVERIFY(fixture.install("attach-fail"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::AttachmentFailed);
    QCOMPARE(outcome(finished).exitCode.value_or(0), 74);
    QVERIFY(!session.videoReady());
}

void SupervisorTests::unresponsiveWorkerIsReaped()
{
    Fixture fixture;
    QVERIFY(fixture.install("ignore-stop"));
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    session.requestStop();
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Stopping);
    QVERIFY(finished.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 9000);
    QCOMPARE(outcome(finished).reason, SessionEnd::Cancelled);
    QVERIFY(outcome(finished).forced);
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Idle);
}

void SupervisorTests::manualSafetyPlatform_data()
{
    QTest::addColumn<QString>("platform");
    QTest::addColumn<bool>("inputAllowed");
    QTest::addColumn<bool>("available");
    QTest::newRow("interactive") << QString("WiNdOwS") << true << true;
    QTest::newRow("mac") << QString("macOS") << true << false;
    QTest::newRow("unknown") << QString() << true << false;
    QTest::newRow("viewer") << QString("windows") << false << false;
}

void SupervisorTests::manualSafetyPlatform()
{
    QFETCH(QString, platform);
    QFETCH(bool, inputAllowed);
    QFETCH(bool, available);
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    qputenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL", "1");
    const QByteArray pin(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    auto candidate = directCandidate();
    candidate.hostPlatform = platform;
    candidate.deviceName = "Windows";
    const auto attempt = session.prepare(candidate);
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 5000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), pin, false,
                           QString(32, 'a'), inputAllowed}, pictureView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.sessionSafety().value("confirmed").toBool(), 3000);
    QCOMPARE(session.sessionSafety().value("sasAvailable").toBool(), available);
    const auto calls = [&] { return Fixture::records(fixture.safetyLog + ".manual").size(); };
    QCOMPARE(calls(), 0);
    session.requestSessionSafety("sas", true);
    if (available) {
        QTRY_COMPARE_WITH_TIMEOUT(calls(), 1, 3000);
        QTRY_VERIFY(!session.sessionSafety().value("sasMessage").toString().isEmpty());
    }
    session.requestStop();
    session.requestSessionSafety("sas", true);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(calls(), available ? 1 : 0);
}

void SupervisorTests::macHostLiveVideoAlongsideSafety_data()
{
    QTest::addColumn<QString>("platform");
    QTest::newRow("macOS") << QStringLiteral("macOS");
    QTest::newRow("Darwin") << QStringLiteral("DaRwIn");
}

void SupervisorTests::macHostLiveVideoAlongsideSafety()
{
    Fixture fixture;
    QVERIFY(fixture.install("video-format"));
    qputenv("AURORA_TEST_PAIRED_PLAYBACK_CONTROL", "1");
    const QByteArray pin(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    auto candidate = directCandidate();
    QFETCH(QString, platform);
    candidate.hostPlatform = platform;
    const auto attempt = session.prepare(candidate);
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), pin, false, QString(32, 'a')},
                          pictureView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.sessionSafety().value("commandAvailable").toBool(), 3000);
    session.refreshVideoBitrate();
    session.refreshSessionSafety();
    QTRY_VERIFY_WITH_TIMEOUT(session.sessionSafety().value("confirmed").toBool(), 3000);
    QVERIFY(session.sessionSafety().value("capabilitiesKnown").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(session.displayState().value("canConfigure").toBool(), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("liveBitrateMaximum").toInt(), 25000, 3000);
    QSignalSpy applied(&session, &SessionSupervisor::videoSettingsApplied);
    QVERIFY2(session.reconfigureVideo(picture("120"), "fps"), qPrintable(session.videoSettingsMessage()));
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 3000);
    QVERIFY(applied.first().first().toBool());
    QTRY_COMPARE_WITH_TIMEOUT(fixture.videoEvents(), QList<QByteArray>({"start 30", "ready 30", "cadence 120"}), 3000);
    QCOMPARE(session.videoSettings().value("fps").toInt(), 120);
    QVERIFY(session.cancel(attempt));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QVERIFY(QFile::exists(fixture.privacyLog + QStringLiteral(".bitrate-reads")));
}

void SupervisorTests::sessionSafetyReconcilesHostState()
{
    Fixture fixture;
    QVERIFY(fixture.install("play"));
    const QByteArray pin(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    const QString id(32, 'a');
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    auto route = privacyRoute(preparedAt(prepared));
    route.selected.supportsSessionPrivacy = false;
    route.revalidated->current->supportsSessionPrivacy = false;
    QVERIFY(session.start({attempt, generation, route, pin, false, id}, makeView(owner)));

    const auto field = [&session](const char *key) { return session.sessionSafety().value(QLatin1String(key)).toBool(); };
    QTRY_VERIFY_WITH_TIMEOUT(field("muteAvailable") && !field("busy"), 3000);
    QVERIFY(field("restoreAudio") && field("keepMutedAvailable") && field("lockAvailable") && !field("lockOnEnd"));
    QVERIFY(!field("muted"));
    QTRY_VERIFY_WITH_TIMEOUT(Fixture::records(fixture.safetyLog).contains("gain-status " + id.toLatin1()), 3000);
    QVERIFY(!session.audioGain().value("available").toBool());

    qputenv("AURORA_TEST_SAFETY_MODE", "pending-status");
    session.requestSessionSafety("mute", true);
    QVERIFY(field("busy") && !field("muted"));
    session.requestSessionSafety("mute", true);
    const auto status = "status " + id.toLatin1();
    QTRY_VERIFY_WITH_TIMEOUT(Fixture::records(fixture.safetyLog).count(status) >= 5 && !field("busy"), 8000);
    QVERIFY(field("muteAvailable"));
    QVERIFY(!field("confirmed"));
    QVERIFY(session.sessionSafety().value("message").toString().isEmpty());
    const auto entries = Fixture::records(fixture.safetyLog);
    QCOMPARE(entries.count("mute-on " + id.toLatin1()), 1);
    QVERIFY(entries.count(status) >= 5);

    qunsetenv("AURORA_TEST_SAFETY_MODE");
    QTRY_VERIFY_WITH_TIMEOUT(field("muted") && field("muteAvailable") && !field("busy"), 6500);
    QCOMPARE(Fixture::records(fixture.safetyLog).count("mute-on " + id.toLatin1()), 1);

    const auto beforeRead = Fixture::records(fixture.safetyLog).count("status " + id.toLatin1());
    session.refreshSessionSafety();
    session.refreshSessionSafety();
    QTest::qWait(400);
    QCOMPARE(Fixture::records(fixture.safetyLog).count(status), beforeRead);
    QVERIFY(field("commandAvailable") && field("confirmed"));
    qputenv("AURORA_TEST_SAFETY_MODE", "retry-lock");
    session.requestSessionSafety("lock-on-end", true);
    QVERIFY(session.sessionSafety().value("requested").toMap().value("lockOnEnd").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(field("lockOnEnd") && field("confirmed"), 6000);
    QCOMPARE(Fixture::records(fixture.safetyLog).count("lock-on " + id.toLatin1()), 2);
    QVERIFY(session.sessionSafety().value("requested").toMap().isEmpty());
    qunsetenv("AURORA_TEST_SAFETY_MODE");

    QVERIFY(session.cancel(attempt));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QVERIFY(!Fixture::records(fixture.safetyLog).contains("finish " + id.toLatin1()));
}

void SupervisorTests::audioGainCoalescesAndReconciles()
{
    Fixture fixture;
    QVERIFY(fixture.install("play"));
    const QByteArray pin(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    qputenv("AURORA_TEST_AUDIO_GAIN_MODE", "enabled");
    const QString id(32, 'a');
    const auto suffix = ' ' + id.toLatin1();
    const auto requests = [&] { return Fixture::records(fixture.safetyLog); };
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared)), pin, false, id}, makeView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("available").toBool(), 3000);
    QCOMPARE(session.audioGain().value("value").toInt(), 100);
    QTRY_VERIFY_WITH_TIMEOUT(session.canChangeRoute(), 3000);

    session.requestAudioGain(72);
    QVERIFY(!session.canChangeRoute());
    session.requestAudioGain(55);
    session.requestAudioGain(0);
    session.requestAudioGain(101);
    QCOMPARE(session.audioGain().value("value").toInt(), 0);
    QVERIFY(!session.requestRouteSwitch(attempt));
    QVERIFY(!session.reconfigureVideo(picture("60")));
    QVERIFY(!session.videoSettingsPending());
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
    QTRY_VERIFY_WITH_TIMEOUT(session.canChangeRoute(), 3000);
    QVERIFY(requests().contains("gain-0" + suffix));
    QCOMPARE(requests().count("gain-72" + suffix), 1);
    QCOMPARE(requests().count("gain-55" + suffix), 0);
    QCOMPARE(requests().count("gain-101" + suffix), 0);
    QCOMPARE(requests().count("gain-status" + suffix), 1);

    qputenv("AURORA_TEST_AUDIO_GAIN_MODE", "lose-reply");
    session.requestAudioGain(41);
    QTRY_COMPARE_WITH_TIMEOUT(requests().count("gain-status" + suffix), 2, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("writable").toBool(), 3000);
    QCOMPARE(session.audioGain().value("value").toInt(), 41);
    QCOMPARE(requests().count("gain-41" + suffix), 1);

    QVERIFY(session.requestRouteSwitch(attempt));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::RouteSwitched);
    QVERIFY(session.audioGain().isEmpty());

    const auto resumed = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 2, 3000);
    QVERIFY(session.start({resumed, generation, privacyRoute(preparedAt(prepared, 1)), pin, true, id}, makeView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("available").toBool(), 3000);
    QCOMPARE(session.audioGain().value("value").toInt(), 41);
    QCOMPARE(requests().count("gain-status" + suffix), 3);
    QCOMPARE(requests().count("gain-41" + suffix), 1);
    QTRY_VERIFY_WITH_TIMEOUT(session.canChangeRoute(), 3000);
    QSignalSpy videoApplied(&session, &SessionSupervisor::videoSettingsApplied);
    QVERIFY(session.reconfigureVideo(audioChange("stereo"), "audio-config"));
    QTRY_COMPARE_WITH_TIMEOUT(videoApplied.size(), 1, 4000);
    QVERIFY(videoApplied.first().first().toBool());
    QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("available").toBool(), 3000);
    QCOMPARE(session.audioGain().value("value").toInt(), 41);
    QVERIFY(session.cancel(resumed));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 3000);
}

void SupervisorTests::sessionSafetyFollowsLogicalConnection()
{
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    const QByteArray pin(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    const QString id(32, 'a');
    const auto launch = "start " + id.toLatin1();
    const auto finish = "finish " + id.toLatin1();
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto startAttempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({startAttempt, generation, privacyRoute(preparedAt(prepared)), pin, false, id}, pictureView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QVERIFY(session.reconfigureVideo(audioChange("stereo"), "audio-config"));
    QTRY_VERIFY_WITH_TIMEOUT(session.videoReady() && !session.videoSettingsPending(), 4000);
    QCOMPARE(Fixture::records(fixture.safetyLog).count(launch), 2);
    QVERIFY(!Fixture::records(fixture.safetyLog).contains(finish));

    QTRY_VERIFY_WITH_TIMEOUT(session.canChangeRoute(), 3000);
    QVERIFY(session.requestRouteSwitch(startAttempt));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(outcome(finished).reason, SessionEnd::RouteSwitched);
    QVERIFY(!Fixture::records(fixture.safetyLog).contains(finish));

    const auto nextAttempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 2, 3000);
    QVERIFY(session.start({nextAttempt, generation, privacyRoute(preparedAt(prepared, 1)), pin, true, id}, pictureView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.sessionSafety().value("lockAvailable").toBool(), 3000);
    QCOMPARE(Fixture::records(fixture.safetyLog).count(launch), 3);
    qputenv("AURORA_TEST_SAFETY_MODE", "hold-finish");
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 4000);
    QCOMPARE(outcome(finished, 1).reason, SessionEnd::Cancelled);
    QCOMPARE(Fixture::records(fixture.safetyLog).count(finish), 1);
}

void SupervisorTests::privacyRetriesReadUntilConfirmed()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    qputenv("AURORA_TEST_PRIVACY_MODE", "unavailable");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared))}, makeView(owner)));

    QTRY_VERIFY_WITH_TIMEOUT(fixture.privacyRequests().size() >= 2, 3500);
    QVERIFY(!session.privacyScreen().toMap().contains("mode"));
    QVERIFY(!session.requestPrivacyAppearance("read"));
    qputenv("AURORA_TEST_PRIVACY_MODE", "failed");
    QTRY_VERIFY_WITH_TIMEOUT(fixture.privacyRequests().size() >= 3, 4500);
    qunsetenv("AURORA_TEST_PRIVACY_MODE");
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 5000);
    const auto confirmed = fixture.privacyRequests();
    for (const auto &read : confirmed)
        QVERIFY(read.startsWith("status "));
    QTest::qWait(600);
    QCOMPARE(fixture.privacyRequests(), confirmed);

    session.refreshPrivacyScreen();
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(fixture.privacyRequests(), confirmed);
}

void SupervisorTests::privacyUnsupportedIsCached()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    qputenv("AURORA_TEST_PRIVACY_MODE", "unsupported");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared))}, makeView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(session.privacyScreenMessage().contains(QStringLiteral("\u4e0d\u652f\u6301")), 3000);
    QVERIFY(!session.privacyScreen().isValid());
    QVERIFY(!session.requestPrivacyAppearance("read"));
    QCOMPARE(fixture.privacyRequests().size(), 2);
    session.refreshPrivacyScreen();
    session.setPrivacyScreen(true);
    QTest::qWait(600);
    QCOMPARE(fixture.privacyRequests().size(), 2);
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::privacyTracksWorkerState()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared))}, makeView(owner)));
    session.setPrivacyScreen(true);
    QVERIFY(fixture.privacyRequests().isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QCOMPARE(fixture.privacyRequests().size(), 1);
    QVERIFY(fixture.privacyRequests().last().startsWith("status "));

    session.setPrivacyScreen(true);
    // The last confirmed value stays visible while the next choice remains editable.
    QVERIFY(privacyValue(session, false, true));
    QCOMPARE(session.privacyScreen().toMap().value("requestedMode").toString(), QString("screensaver"));
    session.setPrivacyScreen(true);
    session.refreshPrivacyScreen();
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, true), 3000);
    QVERIFY(fixture.privacyRequests().last().startsWith("on "));
    QCOMPARE(fixture.privacyRequests().size(), 2);

    session.setPrivacyScreen(false);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QVERIFY(fixture.privacyRequests().last().startsWith("off "));

    qputenv("AURORA_TEST_PRIVACY_MODE", "failed");
    session.setPrivacyScreen(true);
    QTRY_COMPARE_WITH_TIMEOUT(session.privacyScreenMessage(), QStringLiteral("隐私模式切换失败，请重试。"), 3000);
    QCOMPARE(session.privacyScreen().toMap().value("fallbackMode").toString(), QString("off"));
    QVERIFY(session.privacyScreen().toMap().value("writable").toBool());
    QVERIFY(!session.privacyScreen().toMap().contains("mode"));
    QCOMPARE(fixture.privacyRequests().size(), 4);

    // A user can explicitly release privacy without waiting for a status retry.
    qunsetenv("AURORA_TEST_PRIVACY_MODE");
    session.setPrivacyScreen(false);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QCOMPARE(fixture.privacyRequests().size(), 5);
    QVERIFY(fixture.privacyRequests().last().startsWith("off "));
    session.setPrivacyScreen(true);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, true), 3000);
    QCOMPARE(fixture.privacyRequests().size(), 6);
    session.setPrivacyScreen(false);
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    session.setPrivacyMode("display-off");
    QTRY_COMPARE_WITH_TIMEOUT(session.privacyScreen().toMap().value("mode").toString(), QString("display-off"), 3000);
    QVERIFY(session.canChangeRoute());
    QVERIFY(!session.requestDisplay("create", {}));
    session.setPrivacyMode("off");
    QTRY_COMPARE_WITH_TIMEOUT(session.privacyScreen().toMap().value("mode").toString(), QString("off"), 3000);
    qputenv("AURORA_TEST_PRIVACY_MODE", "no-virtual-display");
    session.setPrivacyMode("display-off");
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false) &&
        !session.privacyScreen().toMap().contains("requestedMode"), 3000);
    QCOMPARE(session.privacyScreen().toMap().value("mode").toString(), QString("off"));
    QVERIFY(!session.privacyScreenMessage().isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QVERIFY(!session.privacyScreen().isValid());
}

void SupervisorTests::privacySupportsScreensaverOnly()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    auto route = privacyRoute(preparedAt(prepared));
    route.revalidated->current->supportsSessionPrivacyDisplayOff = false;
    QVERIFY(session.start({attempt, generation, route}, makeView(owner)));
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QCOMPARE(session.privacyScreen().toMap().value("displayOffSupported"), QVariant(false));
    const auto requests = fixture.privacyRequests();
    session.setPrivacyMode("display-off");
    QCOMPARE(fixture.privacyRequests(), requests);
    QVERIFY(privacyValue(session, false));

    session.setPrivacyMode("screensaver");
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, true), 3000);
    QVERIFY(fixture.privacyRequests().last().startsWith("on "));
    session.setPrivacyMode("off");
    QTRY_VERIFY_WITH_TIMEOUT(privacyValue(session, false), 3000);
    QVERIFY(fixture.privacyRequests().last().startsWith("off "));
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
}

void SupervisorTests::privacyRequiresThePreparedRoute()
{
    Fixture fixture;
    QVERIFY(fixture.install());
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    auto wrong = privacyRoute(preparedAt(prepared));
    ++wrong.selected.endpoint.port;
    wrong.revalidated->current = wrong.selected; // Internally consistent, but for another worker endpoint.
    QVERIFY(session.start({attempt, generation, wrong}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    session.refreshPrivacyScreen();
    session.setPrivacyScreen(true);
    QVERIFY(!session.privacyScreen().isValid());
    QVERIFY(!session.privacyScreenMessage().isEmpty());
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QVERIFY(fixture.privacyRequests().isEmpty());
}

void SupervisorTests::publicIpv6SessionControls_data()
{
    QTest::addColumn<QByteArray>("scenario");
    QTest::newRow("authenticated-playback") << QByteArray("off");
    QTest::newRow("pinned-lan") << QByteArray("lan");
    QTest::newRow("privacy-endpoint-absent") << QByteArray("unsupported");
    QTest::newRow("privacy-state-unconfirmed") << QByteArray("unavailable");
    QTest::newRow("old-worker") << QByteArray("legacy");
    QTest::newRow("pin-missing") << QByteArray("no-pin");
    QTest::newRow("endpoint-mismatch") << QByteArray("wrong-port");
}

void SupervisorTests::publicIpv6SessionControls()
{
    using namespace Aurora::Discovery;
    QFETCH(QByteArray, scenario);
    Fixture fixture;
    QVERIFY(fixture.install("video"));
    const bool lan = scenario == "lan";
    qputenv("AURORA_TEST_STREAM_ENDPOINT", lan ? "192.168.1.17:48989" : "[2001:db8::17]:48989");
    const QByteArray pin = scenario == "no-pin" ? QByteArray{} : QByteArray(32, 'f');
    qputenv("AURORA_TEST_STREAM_PIN", pin.toHex());
    if (scenario != "legacy")
        qputenv("AURORA_TEST_PINNED_CONTROL", "1");
    qputenv("AURORA_TEST_PRIVACY_MODE", lan ? QByteArray("off") : scenario);

    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    QSignalSpy privacyChanged(&session, &SessionSupervisor::privacyScreenChanged);
    auto candidate = directCandidate();
    const QHostAddress ipv6(lan ? QStringLiteral("192.168.1.17") : QStringLiteral("2001:db8::17"));
    candidate.route = DirectRoute{ipv6, BundledSunshinePort};
    const auto attempt = session.prepare(candidate);
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    StreamHost selected{{ipv6, BundledSunshinePort}, hostId, "Synthetic"};
    selected.publicIpv6 = !lan;
    if (scenario == "wrong-port")
        ++selected.endpoint.port;
    auto view = pictureView(owner);
    const auto settings = picture("120");
    view.launchOptions = settings.launchOptions;
    view.sessionPreferences = settings.sessionPreferences;
    QVERIFY(session.start({attempt, generation, SessionControlRoute{selected, {}, {}, lan}, pin}, std::move(view)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Connecting, 3000);
    session.refreshPrivacyScreen();
    session.refreshVideoBitrate();
    QVERIFY(fixture.privacyRequests().isEmpty());
    QVERIFY(session.videoSettings().value("bitrate").isNull());

    QFile ready(fixture.videoReadyGate);
    QVERIFY(ready.open(QIODevice::WriteOnly));
    ready.close();
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    const bool controls = lan || scenario == "off" || scenario == "unsupported" || scenario == "unavailable";
    session.refreshVideoBitrate();
    if (controls) {
        QTRY_VERIFY_WITH_TIMEOUT(privacyChanged.size() >= 2, 3000);
        QTRY_COMPARE_WITH_TIMEOUT(session.videoSettings().value("bitrate").toString(), QStringLiteral("20000"), 3000);
        QCOMPARE(session.privacyScreen().toMap().contains("mode"), lan || scenario == "off");
        QVERIFY(session.canChangeRoute());
    } else {
        QVERIFY(!session.privacyScreen().isValid());
        QVERIFY(session.videoSettings().value("bitrate").isNull());
        QVERIFY(session.canChangeRoute());
    }
    session.requestStop();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3000);
    QCOMPARE(fixture.privacyRequests().size(), controls ? 1 : 0);
}

void SupervisorTests::transportLossCanResume_data()
{
    QTest::addColumn<bool>("pinned");
    QTest::addColumn<bool>("quitOnStop");
    QTest::addColumn<bool>("lost");
    QTest::addColumn<bool>("gainPending");
    QTest::newRow("authenticated-loss") << true << false << true << false;
    QTest::newRow("loss-with-queued-gain") << true << false << true << true;
    QTest::newRow("no-bound-certificate") << false << false << true << false;
    QTest::newRow("quit-on-stop") << true << true << true << false;
    QTest::newRow("normal-exit") << true << false << false << false;
}

void SupervisorTests::transportLossCanResume()
{
    QFETCH(bool, pinned);
    QFETCH(bool, quitOnStop);
    QFETCH(bool, lost);
    QFETCH(bool, gainPending);
    Fixture fixture;
    QVERIFY(fixture.install(lost ? "transport-loss" : "exit-on-fixture"));
    if (gainPending)
        qputenv("AURORA_TEST_AUDIO_GAIN_MODE", "hold-write");
    QWindow owner;
    SessionSupervisor session(fixture.program);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(directCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(preparedAt(prepared).verifiesHostIdentity);
    SessionAuthorization authorization{attempt, generation, {}, pinned ? QByteArray(32, 'f') : QByteArray{}};
    if (gainPending) {
        authorization.controls = privacyRoute(preparedAt(prepared));
        authorization.safetySessionId = QString(32, 'a');
    }
    QVERIFY(session.start(authorization, pictureView(owner, quitOnStop)));
    QTRY_COMPARE_WITH_TIMEOUT(session.phase(), SessionSupervisor::Phase::Streaming, 3000);
    if (gainPending) {
        QTRY_VERIFY_WITH_TIMEOUT(session.audioGain().value("available").toBool(), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(session.canChangeRoute(), 3000);
        session.requestAudioGain(35);
        session.requestAudioGain(66);
        QTRY_VERIFY_WITH_TIMEOUT(Fixture::records(fixture.safetyLog).contains("gain-35 " + QByteArray(32, 'a')), 3000);
        QCOMPARE(session.audioGain().value("value").toInt(), 66);
    }

    QFile gate(fixture.exitPlayback);
    QVERIFY(gate.open(QIODevice::WriteOnly));
    gate.close();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3500);
    QCOMPARE(outcome(finished).reason, lost ? SessionEnd::TransportLost : SessionEnd::Exited);
    QCOMPARE(outcome(finished).canResumeAfterLoss, pinned && !quitOnStop && lost);
}

void SupervisorTests::privacyStopsWithPlayback_data()
{
    QTest::addColumn<QString>("trigger");
    QTest::newRow("stop") << QStringLiteral("stop");
    QTest::newRow("relay-loss") << QStringLiteral("relay-loss");
    QTest::newRow("playback-exit") << QStringLiteral("playback-exit");
}

void SupervisorTests::privacyStopsWithPlayback()
{
    QFETCH(QString, trigger);
    const bool loseRelay = trigger == "relay-loss";
    const bool exitPlayback = trigger == "playback-exit";
    Fixture fixture;
    QVERIFY(fixture.install(exitPlayback ? "exit-on-fixture" : "play", loseRelay ? "55012" : "55011"));
    qputenv("AURORA_TEST_PRIVACY_MODE", "hold");
    EmbeddedStatusClient tailnet(QStringLiteral(SESSION_TAILNET_FIXTURE),
        fixture.temp.filePath(loseRelay ? "rpc-close-fault" : "rpc-session"));
    QSignalSpy status(&tailnet, &EmbeddedStatusClient::statusFinished);
    QSignalSpy closed(&tailnet, &EmbeddedStatusClient::closeFinished);
    QVERIFY(tailnet.requestStatus(generation));
    QTRY_COMPARE_WITH_TIMEOUT(status.size(), 1, 2000);

    std::shared_ptr<aurora::tailscale::StreamLease> other;
    if (loseRelay) {
        QSignalSpy opened(&tailnet, &EmbeddedStatusClient::openFinished);
        QVERIFY(tailnet.requestOpen(generation, "peer", peer));
        QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 2000);
        other = opened.first().at(2).value<aurora::tailscale::OpenResult>().lease;
        QVERIFY(other && other->isValid());
    }

    QWindow owner;
    SessionSupervisor session(fixture.program, &tailnet);
    QSignalSpy prepared(&session, &SessionSupervisor::prepared);
    QSignalSpy finished(&session, &SessionSupervisor::finished);
    const auto attempt = session.prepare(embeddedCandidate());
    QTRY_COMPARE_WITH_TIMEOUT(prepared.size(), 1, 3000);
    QVERIFY(session.start({attempt, generation, privacyRoute(preparedAt(prepared))}, makeView(owner)));
    QTRY_COMPARE_WITH_TIMEOUT(fixture.privacyRequests().size(), 1, 3000);
    QCOMPARE(session.phase(), SessionSupervisor::Phase::Streaming);
    const auto request = fixture.privacyRequests().first().split(' ');
    QCOMPARE(request.size(), 2);
    QCOMPARE(request.first(), QByteArray("status"));
    const std::unique_ptr<void, decltype(&CloseHandle)> child(OpenProcess(SYNCHRONIZE, FALSE, request.last().toULong()),
                                                            &CloseHandle);
    QVERIFY(child && WaitForSingleObject(child.get(), 0) == WAIT_TIMEOUT);
    bool exitedAtFinish = false;
    connect(&session, &SessionSupervisor::finished, &session, [&] {
        exitedAtFinish = WaitForSingleObject(child.get(), 0) == WAIT_OBJECT_0;
    });

    if (loseRelay) {
        QVERIFY(other->close());
    } else if (exitPlayback) {
        QFile marker(fixture.exitPlayback);
        QVERIFY(marker.open(QIODevice::WriteOnly));
    } else {
        session.requestStop();
    }
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3500);
    const auto expected = loseRelay ? SessionEnd::RelayLost : exitPlayback ? SessionEnd::Exited : SessionEnd::Cancelled;
    QCOMPARE(outcome(finished).reason, expected);
    QVERIFY(exitedAtFinish && !session.privacyScreen().isValid());
    if (!loseRelay) {
        QTRY_COMPARE_WITH_TIMEOUT(closed.size(), 1, 2000);
        QCOMPARE(closed.first().at(2).value<StatusError>(), StatusError::None);
    }
}
#endif

int main(int argc, char **argv)
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
#endif
    QGuiApplication app(argc, argv);
    SupervisorTests tests;
    return QTest::qExec(&tests, argc, argv);
}

#include "SupervisorTests.moc"
