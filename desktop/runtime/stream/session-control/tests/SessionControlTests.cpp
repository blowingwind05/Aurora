// SPDX-License-Identifier: GPL-3.0-only
#include "SessionControlCore.h"
#include "SessionControlCodec.h"
#include "../../AuroraStreamSessionProtocol.h"

#include <QJsonDocument>
#include <QSignalSpy>
#include <QtTest>

#include <array>
#include <utility>

using namespace Aurora;
using namespace Aurora::SessionControl;
using namespace Aurora::Stream::Control;
using Action = Stream::SessionSafetyAction;
using Change = BitrateSessionController::Change;

namespace {

class FakeTransport final : public SessionControlTransport
{
public:
    Context state;
    QJsonObject saved;
    QList<QByteArray> commands;
    QList<QUuid> cancelled;
    bool acceptCommands = true;
    bool releaseNeedsReply = false;
    bool acceptRelease = true;
    bool acceptRequests = true;
    bool canRestore = false;
    int restoreAttempts = 0;
    SessionControlCore core{*this, [this] {
        ++restoreAttempts;
        return canRestore;
    }};

    FakeTransport()
    {
        state.streaming = true;
        state.activePlayback = true;
        state.controlsAvailable = true;
        state.displayAvailable = true;
        state.privacyAvailable = true;
        state.privacyDisplayOffAvailable = true;
        state.safetyReadable = true;
    }

    Context context() const override { return state; }
    const QJsonObject &preferences() const override { return saved; }

    bool startRequest(Channel channel, const Request &request) override
    {
        auto &pending = pending_[index(channel)];
        if (pending || !acceptRequests)
            return false;
        pending = request;
        ++sent_[index(channel)];
        return true;
    }

    void cancelRequest(Channel channel, const QUuid &token) override
    {
        QCOMPARE(request(channel).token, token);
        cancelled.append(token);
    }

    bool sendDisplayCommand(const QByteArray &command) override
    {
        commands.append(command);
        return acceptCommands && (command != StreamSession::DisplayRelease || acceptRelease);
    }

    bool displayReleaseNeedsReply() const override { return releaseNeedsReply; }

    bool busy(Channel channel) const { return pending_[index(channel)].has_value(); }
    int sent(Channel channel) const { return sent_[index(channel)]; }
    Request request(Channel channel) const { return pending_[index(channel)].value(); }

    bool deliver(Channel channel, Result result)
    {
        const auto pending = std::exchange(pending_[index(channel)], std::nullopt);
        return pending && core.complete(channel, pending->token, result);
    }

    void reply(Channel channel, Result result)
    {
        QVERIFY(deliver(channel, result));
    }

private:
    static std::size_t index(Channel channel) { return static_cast<std::size_t>(channel); }
    static constexpr auto count = static_cast<std::size_t>(Channel::Count);
    std::array<std::optional<Request>, count> pending_;
    std::array<int, count> sent_{};
};

QJsonObject displaySnapshot(int active = 1, const QString &status = QStringLiteral("ok"))
{
    return {{"status", status}, {"activeDisplayId", active}, {"canCreate", true}, {"canSelect", true},
        {"canConfigure", true}, {"videoWidth", 1920}, {"videoHeight", 1080}, {"videoFps", 60},
        {"displays", QJsonArray{
            QJsonObject{{"id", 1}, {"name", "Physical"}, {"kind", "physical"}, {"ready", true},
                        {"width", 3840}, {"height", 2160},
                        {"selectable", true}, {"removable", true}},
            QJsonObject{{"id", 2}, {"name", "Virtual"}, {"kind", "virtual"}, {"ready", true},
                        {"selectable", true}, {"removable", true}}
        }}};
}

QByteArray json(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

void replyDisplay(FakeTransport &transport, const QJsonObject &snapshot = displaySnapshot())
{
    Result result{Status::DisplayReported};
    result.displaySnapshot = json(snapshot);
    transport.reply(Channel::Display, result);
}

void replyBitrate(FakeTransport &transport, Status status, int kbps, quint32 revision,
                  const QString &session = QStringLiteral("encoder"))
{
    Result result{status};
    result.bitrate = VideoBitrate{session, kbps, kbps, 20000, revision};
    transport.reply(Channel::Bitrate, result);
}

void replyGain(FakeTransport &transport, int gain)
{
    Result result{Status::SafetyReported};
    result.audioGain = gain;
    transport.reply(Channel::AudioGain, result);
}

void prepareDisplay(FakeTransport &transport, const QJsonObject &snapshot = displaySnapshot())
{
    transport.core.privacy().refresh();
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QVERIFY(transport.core.display().requestDisplay("list"));
    replyDisplay(transport, snapshot);
}

} // namespace

class SessionControlTests final : public QObject
{
    Q_OBJECT

private slots:
    void adaptationUsesFreshNetworkSignals();
    void adaptationRespectsManualCeiling();
    void adaptationDoesNotReconnectOrPersist();
    void sameDisplayPendingRequiresConfiguration_data();
    void sameDisplayPendingRequiresConfiguration();
    void bitrateRevisionAndRange();
    void bitrateRetriesAndCancellation();
    void bitrateLateWriteAfterReset();
    void bitrateReportsUnsupportedLiveChange();
    void displayInventoryAndRecovery();
    void displayDiscoveryRetries();
    void displayBackgroundRefresh();
    void displayInventorySurvivesMissingActiveOutput();
    void displayInventoryAcceptsLargeValidSnapshot();
    void displayRefreshAfterRejection();
    void displaySelectAndPresentation();
    void displaySwitchAcceptsAlreadyCommittedReply();
    void displayHotFormat();
    void displayChroma();
    void displayVideoFormats();
    void formatRetryAndResize();
    void formatPriorityAndRelease();
    void preferHardwareChroma();
    void formatHostRejection();
    void displaySelectionSupersedesCadence();
    void displayCadence_data();
    void displayCadence();
    void displayPauseRefused();
    void displayCadenceBarrier_data();
    void displayCadenceBarrier();
    void resolutionPresetsFollowDisplayAspect();
    void displayReleaseResult_data();
    void displayReleaseResult();
    void displayRestoresFormatWhenPresentationFails();
    void displayBarriersTimeoutAndReset();
    void displaySwitchDeadline();
    void privacyModeAndDisplayRefresh();
    void privacyProtectionModesSwitchDirectly();
    void privacyDisplayRestorationSettles();
    void privacyTransitionIgnoresInventoryRequestedBeforeConfirmation();
    void privacyAppearanceAndCancellation();
    void privacyIgnoresLateSave();
    void privacyRetryAndUnsupported();
    void privacyModeFailureDoesNotDisableStatus();
    void virtualDisplayInventoryChangesUseHostCapabilities();
    void privacyEnableFeedback();
    void latestControlWins();
    void idleServiceHonorsRefreshAndFeedbackDeadlines();
    void screensaverAllowsDisplayChanges();
    void screensaverRestoredAfterPlaybackReplacement();
    void manualSafety();
    void safetyPreferencesAndFinish();
    void safetyReadsBackAfterLostWrite();
    void audioGainCoalescesAndReadsBack();
    void audioGainCanReverseAnOutstandingWrite();
    void audioGainVerifiesLostAcknowledgment();
    void audioGainReadRetryAndRevoke();
};

void SessionControlTests::sameDisplayPendingRequiresConfiguration_data()
{
    QTest::addColumn<QJsonValue>("canConfigure");
    QTest::addColumn<int>("pending");
    QTest::addColumn<bool>("accepted");
    QTest::newRow("false") << QJsonValue(false) << 1 << false;
    QTest::newRow("true") << QJsonValue(true) << 1 << true;
    QTest::newRow("absent") << QJsonValue(QJsonValue::Undefined) << 1 << false;
    QTest::newRow("string") << QJsonValue(QStringLiteral("true")) << 1 << false;
    QTest::newRow("other-display") << QJsonValue(false) << 2 << true;
}

void SessionControlTests::sameDisplayPendingRequiresConfiguration()
{
    QFETCH(QJsonValue, canConfigure);
    QFETCH(int, pending);
    QFETCH(bool, accepted);
    auto snapshot = displaySnapshot();
    snapshot.insert("canConfigure", canConfigure);
    snapshot.insert("pendingDisplayId", pending);
    snapshot.insert("switchGeneration", 10);
    const auto parsed = AuroraDisplayControls::snapshot(json(snapshot));
    QCOMPARE(parsed.value("displays").toList().size(), 2);
    QCOMPARE(parsed.value("switchUnconfirmed").toBool(), !accepted);
    if (accepted)
        QCOMPARE(parsed.value("pendingDisplayId").toString(), QString::number(pending));
}

void SessionControlTests::adaptationUsesFreshNetworkSignals()
{
    AdaptiveBitrate policy;
    const NetworkSample clean{6000, 14000, 0, 2000, 20, false};
    const NetworkSample queue{6000, 14000, 0, 2000, 120, false};
    const NetworkSample idle{200, 300, 0, 3000, 150, false};
    const NetworkSample slow{3000, 12000, 0, 55000, 140, false};
    const NetworkSample isolatedLoss{6000, 14000, 400, 2000, 20, false};
    auto feed = [&](int ms, NetworkSample sample) { return policy.suggest(ms, sample, 18000, 15000, 18000); };
    QCOMPARE(feed(0, clean), 0);
    QCOMPARE(feed(1000, idle), 0);
    QCOMPARE(feed(2000, idle), 0);
    QCOMPARE(feed(3000, slow), 0);
    QCOMPARE(feed(4000, slow), 0);
    QCOMPARE(feed(5000, isolatedLoss), 0);
    QCOMPARE(feed(6000, isolatedLoss), 0);
    QCOMPARE(feed(7000, queue), 0);
    QCOMPARE(feed(7000, queue), 0);
    QCOMPARE(feed(11000, queue), 0); // Old RTT baseline has expired.
    QCOMPARE(feed(12000, clean), 0);
    QCOMPARE(feed(13000, queue), 0);
    QCOMPARE(feed(14000, queue), 14400);
    QCOMPARE(feed(15000, queue), 0);
    QCOMPARE(feed(16000, queue), 0); // A latency step alone cannot cause repeated cuts.
    const NetworkSample severe{2600, 2000, 2000, 2000, 120, true};
    QCOMPARE(policy.suggest(17000, severe, 500, 300, 500), 0);
    QCOMPARE(policy.suggest(18000, severe, 500, 300, 500), 0);
}

void SessionControlTests::adaptationRespectsManualCeiling()
{
    FakeTransport t;
    auto &b = t.core.bitrate();
    QSignalSpy manual(&b, &BitrateSessionController::changeFinished);
    b.refresh();
    replyBitrate(t, Status::BitrateReported, 16000, 2);
    const NetworkSample bad{3000, 3000, 2000, 2000, 200, true};
    const NetworkSample good{6000, 15000, 0, 2000, 20, false};
    b.observeNetwork(0, good);
    b.observeNetwork(1000, bad);
    QVERIFY(!b.busy());
    b.observeNetwork(2000, bad);
    QCOMPARE(t.request(Channel::Bitrate).bitrate->kbps, 8000);
    QCOMPARE(t.request(Channel::Bitrate).bitrate->revision, quint32(2));
    replyBitrate(t, Status::BitrateApplied, 8000, 3);
    QVariantMap settings;
    b.addSettings(settings);
    QCOMPARE(settings.value("bitrate").toInt(), 16000);
    QCOMPARE(settings.value("effectiveBitrateKbps").toInt(), 8000);
    QVERIFY(b.temporaryRate());
    for (int ms = 3000; ms < 8000; ms += 1000) b.observeNetwork(ms, good);
    QVERIFY(!b.busy());
    b.observeNetwork(8000, good);
    QCOMPARE(t.request(Channel::Bitrate).bitrate->kbps, 9000);
    replyBitrate(t, Status::BitrateApplied, 9000, 4);
    b.setAdaptiveEnabled(false);
    b.observeNetwork(8500, bad);
    QCOMPARE(t.request(Channel::Bitrate).bitrate->kbps, 16000);
    replyBitrate(t, Status::BitrateApplied, 16000, 5);
    b.observeNetwork(8600, bad);
    b.observeNetwork(8700, bad);
    QVERIFY(!b.busy());
    b.setAdaptiveEnabled(true);
    QCOMPARE(manual.size(), 0);
    QCOMPARE(b.requestChange(10000, 16000), Change::Started);
    replyBitrate(t, Status::BitrateApplied, 10000, 6);
    QVERIFY(!b.temporaryRate());
    for (int ms = 9000; ms < 30000; ms += 1000) b.observeNetwork(ms, good);
    QVERIFY(!b.busy());
    QCOMPARE(manual.size(), 1);
    QCOMPARE(b.liveBitrate()->requestedKbps, 10000);
}

void SessionControlTests::adaptationDoesNotReconnectOrPersist()
{
    FakeTransport t;
    auto &b = t.core.bitrate();
    QSignalSpy fallback(&b, &BitrateSessionController::liveChangeUnsupported);
    QSignalSpy manual(&b, &BitrateSessionController::changeFinished);
    const NetworkSample bad{3000, 2000, 2000, 2000, 120, true};
    b.refresh();
    replyBitrate(t, Status::BitrateReported, 15000, 5);
    t.state.videoSettingsPending = true;
    b.observeNetwork(0, bad);
    b.observeNetwork(1000, bad);
    QVERIFY(!b.busy());
    t.state.videoSettingsPending = false;
    b.observeNetwork(2000, bad);
    b.observeNetwork(3000, bad);
    const auto sent = t.request(Channel::Bitrate);
    QCOMPARE(sent.operation, Operation::BitrateSet);
    t.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    QCOMPARE(t.request(Channel::Bitrate).operation, Operation::BitrateStatus);
    replyBitrate(t, Status::BitrateReported, 15000, 5);
    b.observeNetwork(4000, bad);
    b.observeNetwork(5000, bad);
    QVERIFY(!b.busy());
    QCOMPARE(fallback.size(), 0);
    QCOMPARE(manual.size(), 0);
    b.reset();
    QVERIFY(!b.temporaryRate());
    QVERIFY(!t.core.complete(Channel::Bitrate, sent.token, {Status::BitrateApplied}));
}

void SessionControlTests::bitrateRevisionAndRange()
{
    FakeTransport transport;
    auto &bitrate = transport.core.bitrate();
    QSignalSpy changed(&bitrate, &BitrateSessionController::changed);
    QSignalSpy finished(&bitrate, &BitrateSessionController::changeFinished);
    QCOMPARE(bitrate.requestChange(499, 15000), Change::Unavailable);
    QCOMPARE(bitrate.requestChange(15000, 15000), Change::Unchanged);
    QCOMPARE(bitrate.requestChange(16000, 15000), Change::Unconfirmed);
    QCOMPARE(transport.request(Channel::Bitrate).operation, Operation::BitrateStatus);
    QCOMPARE(bitrate.requestChange(16000, 15000), Change::Busy);
    replyBitrate(transport, Status::BitrateReported, 14000, 8);

    QCOMPARE(bitrate.requestChange(20001, 15000), Change::Unavailable);
    QCOMPARE(bitrate.requestChange(20000, 15000), Change::Started);
    const auto request = transport.request(Channel::Bitrate);
    QVariantMap inFlight;
    bitrate.addSettings(inFlight);
    QCOMPARE(inFlight.value("bitrate").toInt(), 14000);
    QCOMPARE(inFlight.value("pendingKbps").toInt(), 20000);
    QVERIFY(inFlight.value("bitratePending").toBool());
    QCOMPARE(inFlight.value("bitrateMaximum").toInt(), 150000);
    QCOMPARE(request.operation, Operation::BitrateSet);
    QVERIFY(request.bitrate);
    QCOMPARE(request.bitrate->kbps, 20000);
    QCOMPARE(request.bitrate->session, QStringLiteral("encoder"));
    QCOMPARE(request.bitrate->revision, quint32(8));
    replyBitrate(transport, Status::BitrateApplied, 20000, 7);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.takeFirst().first().toBool(), false);
    QVERIFY(transport.busy(Channel::Bitrate));
    replyBitrate(transport, Status::BitrateReported, 3000, 99, QStringLiteral("other-encoder"));
    QVariantMap settings;
    bitrate.addSettings(settings);
    QCOMPARE(settings.value("bitrate").toInt(), 14000);
    QVERIFY(!settings.value("bitratePending").toBool());
    QVERIFY(!settings.value("bitrateError").toString().isEmpty());
    QVERIFY(!settings.contains("liveBitrateMaximum"));
    QCOMPARE(bitrate.requestChange(18000, 15000), Change::Unconfirmed);
    QCOMPARE(transport.sent(Channel::Bitrate), 3);
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Bitrate), 4, 1100);
    replyBitrate(transport, Status::BitrateReported, 14000, 8);
    QVERIFY(changed.last().first().toString().isEmpty());
    QCOMPARE(bitrate.requestChange(18000, 15000), Change::Started);
    replyBitrate(transport, Status::BitrateApplied, 18000, 9);
    QCOMPARE(finished.takeFirst().first().toBool(), true);
    bitrate.addSettings(settings);
    QCOMPARE(settings.value("liveBitrateMaximum").toInt(), 20000);
    QCOMPARE(settings.value("bitrate").toInt(), 18000);
    QVERIFY(settings.value("bitrateError").toString().isEmpty());
}

void SessionControlTests::bitrateLateWriteAfterReset()
{
    FakeTransport transport;
    auto &controller = transport.core.bitrate();
    QSignalSpy finished(&controller, &BitrateSessionController::changeFinished);
    controller.refresh();
    replyBitrate(transport, Status::BitrateReported, 14000, 8);
    QCOMPARE(controller.requestChange(18000, 14000), Change::Started);
    transport.reply(Channel::Bitrate, {Status::BitrateRejected});
    QCOMPARE(finished.count(), 1);
    finished.clear();
    QCOMPARE(controller.requestChange(18000, 14000), Change::Started);
    const auto oldWrite = transport.request(Channel::Bitrate).token;
    controller.reset();
    Result late{Status::BitrateApplied};
    late.bitrate = VideoBitrate{"encoder", 18000, 18000, 20000, 9};
    QVERIFY(!transport.deliver(Channel::Bitrate, late));
    controller.refresh();
    QVERIFY(!transport.core.complete(Channel::Bitrate, oldWrite, late));
    QVERIFY(controller.busy());
    replyBitrate(transport, Status::BitrateReported, 9000, 1, "new-encoder");
    QVariantMap state;
    controller.addSettings(state);
    QCOMPARE(state.value("bitrate").toInt(), 9000);
    QVERIFY(!state.value("bitratePending").toBool());
    QVERIFY(state.value("bitrateError").toString().isEmpty());
    QVERIFY(finished.isEmpty());
}

void SessionControlTests::bitrateRetriesAndCancellation()
{
    FakeTransport transport;
    auto &bitrate = transport.core.bitrate();
    bitrate.refresh();
    for (const auto delay : {350, 700, 1400, 2800}) {
        const int sent = transport.sent(Channel::Bitrate);
        transport.reply(Channel::Bitrate, {Status::TimedOut});
        QTest::qWait(delay / 2);
        bitrate.refresh();
        QCOMPARE(transport.sent(Channel::Bitrate), sent);
        QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Bitrate), sent + 1, delay + 600);
    }
    transport.reply(Channel::Bitrate, {Status::TimedOut});
    QTest::qWait(400);
    QCOMPARE(transport.sent(Channel::Bitrate), 5);
    bitrate.refresh();
    const auto token = transport.request(Channel::Bitrate).token;
    QVERIFY(!transport.core.complete(Channel::Bitrate, QUuid::createUuid(), {Status::TimedOut}));
    transport.state.finishing = true;
    bitrate.reset();
    QCOMPARE(transport.cancelled, QList<QUuid>{token});
    QVERIFY(!transport.deliver(Channel::Bitrate, {Status::Cancelled}));
    QVERIFY(!bitrate.busy());
    QVERIFY(!transport.core.complete(Channel::Bitrate, token, {Status::TimedOut}));

    transport.state.finishing = false;
    bitrate.refresh();
    transport.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Bitrate), 1200);
    transport.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    bitrate.refresh();
    QVERIFY(!transport.busy(Channel::Bitrate));
    QCOMPARE(bitrate.requestChange(18000, 15000), Change::Unavailable);
}

void SessionControlTests::bitrateReportsUnsupportedLiveChange()
{
    FakeTransport transport;
    auto &bitrate = transport.core.bitrate();
    QSignalSpy unsupported(&bitrate, &BitrateSessionController::liveChangeUnsupported);
    QVERIFY(!bitrate.statusChecked());
    bitrate.refresh();
    QVERIFY(bitrate.needsService());
    replyBitrate(transport, Status::BitrateReported, 14000, 8);
    QVERIFY(bitrate.statusChecked());
    QCOMPARE(bitrate.liveBitrate()->encoderKbps, 14000);
    QCOMPARE(bitrate.requestChange(16000, 14000), Change::Started);
    transport.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    QCOMPARE(unsupported.size(), 1);
    QCOMPARE(unsupported.first().first().toInt(), 16000);
    QCOMPARE(transport.request(Channel::Bitrate).operation, Operation::BitrateStatus);
    transport.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    QVERIFY(bitrate.liveBitrate().has_value());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Bitrate), 1200);
    transport.reply(Channel::Bitrate, {Status::CapabilityUnavailable});
    QVERIFY(!bitrate.liveBitrate());
    QVERIFY(bitrate.needsService());
    QVERIFY(!bitrate.busy());
    QTRY_VERIFY_WITH_TIMEOUT(!bitrate.needsService(), 5000);
}

void SessionControlTests::displayInventoryAndRecovery()
{
    FakeTransport transport;
    auto &display = transport.core.display();
    QVERIFY(!display.requestDisplay("create"));
    prepareDisplay(transport);
    QVERIFY(!display.requestDisplay("remove", "1"));
    QVERIFY(!display.requestDisplay("remove", "02"));
    QVERIFY(display.requestDisplay("create"));
    const auto create = transport.request(Channel::Display).display;
    QCOMPARE(create.operation, QStringLiteral("create"));
    QVERIFY(create.createRequest);
    QCOMPARE(display.state().value("creating").toBool(), true);
    replyDisplay(transport, displaySnapshot(1, "capacity"));
    QCOMPARE(display.state().value("message").toString(), QStringLiteral("当前会话已达到虚拟显示器上限。"));
    QVERIFY(display.requestDisplay("remove", "2"));
    QCOMPARE(transport.request(Channel::Display).display.id, quint32(2));
    transport.reply(Channel::Display, {Status::TimedOut});
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    replyDisplay(transport);
    QCOMPARE(display.state().value("message").toString(), QStringLiteral("被控端未确认显示器变更。"));
}

void SessionControlTests::displayDiscoveryRetries()
{
    FakeTransport transport;
    auto &display = transport.core.display();
    display.discover();
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    transport.reply(Channel::Display, {Status::TimedOut});
    QVERIFY(display.needsService());
    display.discover();
    QCOMPARE(transport.sent(Channel::Display), 1);
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Display), 2, 1500);
    transport.reply(Channel::Display, {Status::CapabilityUnavailable});
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Display), 3, 1200);
    transport.reply(Channel::Display, {Status::CapabilityUnavailable});
    QVERIFY(!display.needsService());

    display.reset();
    display.discover();
    replyDisplay(transport);
    display.discover();
    QCOMPARE(transport.sent(Channel::Display), 4);
}

void SessionControlTests::displayBackgroundRefresh()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QVERIFY(display.requestDisplay("create"));
    replyDisplay(transport, displaySnapshot(1, "capacity"));
    const auto message = display.state().value("message").toString();
    QVERIFY(!message.isEmpty());

    transport.state.streaming = false;
    display.refresh();
    QVERIFY(!transport.busy(Channel::Display));
    transport.state.streaming = true;
    display.refresh();
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    const auto sent = transport.sent(Channel::Display);
    display.refresh();
    QCOMPARE(transport.sent(Channel::Display), sent);
    replyDisplay(transport, {{"status", "not-ready"}});
    QCOMPARE(display.state().value("message").toString(), message);
    QCOMPARE(display.state().value("displays").toList().size(), 2);
    QVERIFY(display.needsService());

    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Display), sent + 1, 5000);
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(display.state().value("activeDisplayId").toString(), QStringLiteral("2"));
    QCOMPARE(display.state().value("message").toString(), message);
    QVERIFY(display.needsService());
}

void SessionControlTests::displayInventorySurvivesMissingActiveOutput()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    display.refresh();

    auto waiting = displaySnapshot(2, QStringLiteral("not-ready"));
    auto outputs = waiting.value("displays").toArray();
    auto waking = outputs[1].toObject();
    waking.insert("ready", false);
    outputs[1] = waking;
    waiting.insert("displays", outputs);
    replyDisplay(transport, waiting);
    QCOMPARE(display.state().value("displays").toList().size(), 2);
    QVERIFY(display.state().value("activeDisplayId").toString().isEmpty());
    QVERIFY(!display.state().value("canConfigure").toBool());
    QVERIFY(!display.state().value("displays").toList().last().toMap().value("selectable").toBool());

    waiting.remove("activeDisplayId");
    const auto parsed = AuroraDisplayControls::snapshot(json(waiting));
    QVERIFY(!parsed.isEmpty());
    QCOMPARE(parsed.value("displays").toList().size(), 2);
}

void SessionControlTests::displayInventoryAcceptsLargeValidSnapshot()
{
    auto inventory = displaySnapshot();
    const auto sample = inventory.value("displays").toArray().first().toObject();
    QJsonArray outputs;
    for (int id = 1; id <= 32; ++id) {
        auto output = sample;
        output.insert("id", id);
        output.insert("name", QString(128, QChar(0x663e)));
        outputs.append(output);
    }
    inventory.insert("displays", outputs);
    const auto payload = json(inventory);
    QVERIFY(payload.size() > 8192);
    QCOMPARE(AuroraDisplayControls::snapshot(payload).value("displays").toList().size(), 32);
    inventory.remove("videoFps");
    const auto partial = AuroraDisplayControls::snapshot(json(inventory));
    QCOMPARE(partial.value("displays").toList().size(), 32);
    QVERIFY(!partial.contains("videoWidth"));
    QVERIFY(AuroraDisplayControls::snapshot(payload + QByteArray(StreamSession::DisplaySnapshotMaxBytes, ' ')).isEmpty());
}

void SessionControlTests::displayRefreshAfterRejection()
{
    FakeTransport transport;
    prepareDisplay(transport);
    transport.releaseNeedsReply = true;
    auto &display = transport.core.display();
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    replyDisplay(transport, displaySnapshot(1, "not-ready"));
    QVERIFY(display.switchActive());
    QTest::qWait(200);
    QVERIFY(!transport.busy(Channel::Display));
    display.confirmDisplayRelease(true);
    const auto message = display.state().value("message").toString();
    QVERIFY(!message.isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    auto remaining = displaySnapshot();
    remaining.insert("displays", QJsonArray{remaining.value("displays").toArray().first()});
    replyDisplay(transport, remaining);
    QCOMPARE(display.state().value("displays").toList().size(), 1);
    QCOMPARE(display.state().value("message").toString(), message);
    QVERIFY(!display.requestDisplay("select", "2"));
    QVERIFY(display.needsService());
}

void SessionControlTests::displaySelectAndPresentation()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QVERIFY(!display.requestDisplay("select", "1"));
    QVERIFY(display.requestDisplay("select", "2"));
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPause));
    QVERIFY(!transport.core.allowsPlaybackReplacement());
    display.beginPausedDisplaySwitch(true);
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("select"));
    auto pending = displaySnapshot();
    pending.insert("pendingDisplayId", 2);
    pending.insert("switchGeneration", 42);
    pending.insert("firstFrame", 7);
    replyDisplay(transport, pending);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPresent) + "42,7\n");
    QVERIFY(!transport.busy(Channel::Display));
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    QVERIFY(transport.core.allowsPlaybackReplacement());
    QCOMPARE(display.state().value("activeDisplayId").toString(), QStringLiteral("2"));
}

void SessionControlTests::displaySwitchAcceptsAlreadyCommittedReply()
{
    FakeTransport transport;
    prepareDisplay(transport);
    transport.releaseNeedsReply = true;
    auto &display = transport.core.display();
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(stopped.size(), 0);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    QVERIFY(display.switchActive());
    display.confirmDisplayRelease(true);
    QVERIFY(!display.switchActive());
    QCOMPARE(stopped.size(), 0);
    QCOMPARE(display.state().value("activeDisplayId").toString(), QStringLiteral("2"));
}

void SessionControlTests::displayCadence_data()
{
    QTest::addColumn<QString>("status");
    QTest::addColumn<bool>("refreshing");
    QTest::newRow("pending-then-confirmed") << QStringLiteral("pending") << false;
    QTest::newRow("silent-list-in-flight") << QStringLiteral("pending") << true;
    QTest::newRow("denied-without-inventory") << QStringLiteral("denied") << false;
    QTest::newRow("busy") << QStringLiteral("busy") << false;
    QTest::newRow("invalid-request") << QStringLiteral("invalid-request") << false;
}

void SessionControlTests::displayCadence()
{
    QFETCH(QString, status);
    QFETCH(bool, refreshing);
    FakeTransport transport;
    auto snapshot = displaySnapshot();
    snapshot.insert("canSetFps", true);
    // Only the refreshed inventory advertises cadence in the in-flight case.
    prepareDisplay(transport, refreshing ? displaySnapshot() : snapshot);
    auto &display = transport.core.display();
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);

    QUuid inventoryToken;
    if (refreshing) {
        display.refresh();
        QVERIFY(transport.busy(Channel::Display));
        QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
        inventoryToken = transport.request(Channel::Display).token;
        QVERIFY(!display.state().value("busy").toBool());
    }
    QVERIFY(display.beginDisplaySwitch("1", {1920, 1080, 120}));
    if (refreshing) {
        QVERIFY(display.switchActive());
        QVERIFY(transport.busy(Channel::Display));
        QCOMPARE(transport.request(Channel::Display).token, inventoryToken);
        QVERIFY(transport.cancelled.isEmpty());
        QVERIFY(transport.commands.isEmpty());
        QVERIFY(finished.isEmpty());
        replyDisplay(transport, snapshot);
    }
    QVERIFY(transport.commands.isEmpty());
    QVERIFY(transport.busy(Channel::Display));
    const auto cadence = transport.request(Channel::Display).display;
    QCOMPARE(cadence.operation, QStringLiteral("cadence"));
    QCOMPARE(cadence.id, quint32(1));
    QCOMPARE(cadence.createRequest, quint32(0));
    QCOMPARE(cadence.width, 1920);
    QCOMPARE(cadence.height, 1080);
    QCOMPARE(cadence.fps, 120);

    auto response = status == QStringLiteral("denied") ? QJsonObject{} : snapshot;
    response.insert("status", status);
    if (status != QStringLiteral("denied"))
        response.insert("displayId", 1);
    replyDisplay(transport, response);
    const bool applied = status == QStringLiteral("pending");
    if (applied) {
        QVERIFY(display.switchActive());
        QVERIFY(finished.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
        QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
        QVERIFY(transport.commands.isEmpty());
        snapshot.insert("videoFps", 120);
        replyDisplay(transport, snapshot);
    }
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).toBool(), applied);
    QCOMPARE(finished.first().at(1).toBool(), false);
    QVERIFY(!display.switchActive());
    if (applied) {
        QCOMPARE(transport.commands.size(), 1);
        QCOMPARE(transport.commands.first(), QByteArray("aurora-video-cadence,120\n"));
    } else {
        QVERIFY(transport.commands.isEmpty());
    }
    QVERIFY(stopped.isEmpty());
    QCOMPARE(transport.restoreAttempts, 0);
}

void SessionControlTests::displayPauseRefused()
{
    FakeTransport transport;
    prepareDisplay(transport);
    transport.releaseNeedsReply = true;
    auto &display = transport.core.display();
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    const int sent = transport.sent(Channel::Display);
    QVERIFY(display.beginDisplaySwitch("1", {2560, 1440, 120}));
    display.beginPausedDisplaySwitch(false);
    QCOMPARE(transport.commands.size(), 1);
    QCOMPARE(transport.commands.first(), QByteArray(StreamSession::DisplayPause));
    QCOMPARE(transport.sent(Channel::Display), sent);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).toBool(), false);
    QCOMPARE(finished.first().at(1).toBool(), false);
    QVERIFY(!display.switchActive());
    QVERIFY(transport.core.allowsPlaybackReplacement());
    QVERIFY(stopped.isEmpty());
    QCOMPARE(transport.restoreAttempts, 0);
}

void SessionControlTests::displayCadenceBarrier_data()
{
    QTest::addColumn<bool>("resize");
    QTest::newRow("legacy-host-fps-only") << false;
    QTest::newRow("cadence-host-resize") << true;
}

void SessionControlTests::displayCadenceBarrier()
{
    QFETCH(bool, resize);
    FakeTransport transport;
    auto snapshot = displaySnapshot();
    if (resize)
        snapshot.insert("canSetFps", true);
    prepareDisplay(transport, snapshot);
    auto &display = transport.core.display();
    const int width = resize ? 2560 : 1920;
    const int height = resize ? 1440 : 1080;
    QVERIFY(display.beginDisplaySwitch("1", {width, height, 120}));
    QCOMPARE(transport.commands.size(), 1);
    QCOMPARE(transport.commands.first(), QByteArray(StreamSession::DisplayPause));
    QVERIFY(!transport.busy(Channel::Display));
    display.beginPausedDisplaySwitch(true);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) +
             QByteArray::number(width) + ',' + QByteArray::number(height) + ",120\n");
    QVERIFY(!transport.busy(Channel::Display));
    display.beginPreparedVideoFormat(true);
    QVERIFY(transport.busy(Channel::Display));
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("configure"));
    auto pending = snapshot;
    pending.insert("pendingDisplayId", 1);
    pending.insert("switchGeneration", 12);
    pending.insert("firstFrame", 7);
    replyDisplay(transport, pending);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPresent) + "12,7\n");
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    snapshot.insert("switchGeneration", 12);
    snapshot.insert("videoWidth", width);
    snapshot.insert("videoHeight", height);
    snapshot.insert("videoFps", 120);
    replyDisplay(transport, snapshot);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    QVERIFY(!display.switchActive());
}

void SessionControlTests::displaySelectionSupersedesCadence()
{
    for (int actual : {60, 120}) {
        FakeTransport transport;
        auto snapshot = displaySnapshot();
        snapshot.insert("canSetFps", true);
        prepareDisplay(transport, snapshot);
        auto &display = transport.core.display();
        QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
        QVERIFY(display.beginDisplaySwitch("1", {1920, 1080, 120}));
        QVERIFY(display.state().value("cadenceOnly").toBool());
        QVERIFY(!display.requestDisplay("create"));
        QVERIFY(display.requestDisplay("select", "2"));
        QCOMPARE(display.state().value("switchTarget").toString(), QStringLiteral("2"));
        snapshot.insert("videoFps", 120);
        replyDisplay(transport, snapshot);
        QVERIFY(finished.isEmpty());
        display.beginPausedDisplaySwitch(true);
        snapshot.insert("pendingDisplayId", 2);
        snapshot.insert("switchGeneration", 42);
        snapshot.insert("firstFrame", 7);
        replyDisplay(transport, snapshot);
        QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
        auto switched = displaySnapshot(2);
        switched.insert("canSetFps", true);
        switched.insert("videoHeight", 1200);
        switched.insert("videoFps", actual);
        replyDisplay(transport, switched);
        if (actual != 120) {
            QVERIFY(finished.isEmpty());
            const auto retry = transport.request(Channel::Display).display;
            QCOMPARE(retry.operation, QStringLiteral("cadence"));
            QCOMPARE(retry.id, quint32(2));
            QCOMPARE(retry.height, 1200);
            switched.insert("videoFps", 120);
            replyDisplay(transport, switched);
        }
        QCOMPARE(finished.size(), 1);
        QVERIFY(finished.first().at(0).toBool());
        QVERIFY(!transport.busy(Channel::Display));
    }
}

void SessionControlTests::displayHotFormat()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    const QVariantMap current{{"resolution", "1920x1080"}, {"fps", 60}};
    auto plan = display.planVideoFormat(current, {{"resolution", "host"}, {"fps", 60}}, {});
    QVERIFY(plan && !plan->alreadyCurrent);
    QCOMPARE(plan->displayId, QStringLiteral("1"));
    QVERIFY(plan->format == (AuroraDisplayControls::VideoFormat{3840, 2160, 60}));
    plan = display.planVideoFormat({{"resolution", "1280x720"}, {"fps", 60}}, current, {});
    QVERIFY(plan && plan->alreadyCurrent);
    QVERIFY(!display.planVideoFormat(current, {{"resolution", "2560x1440"}, {"fps", 17}}, {}));
    QVERIFY(!display.planVideoFormat(current, {{"resolution", "2560x1440"}, {"fps", 60}, {"hdr", true}}, {}));
    QVERIFY(display.beginDisplaySwitch("1", {2560, 1440, 120}));
    display.beginPausedDisplaySwitch(true);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) + "2560,1440,120\n");
    display.beginPreparedVideoFormat(true);
    const auto configure = transport.request(Channel::Display).display;
    QCOMPARE(configure.operation, QStringLiteral("configure"));
    QCOMPARE(configure.width, 2560);
    QCOMPARE(configure.height, 1440);
    QCOMPARE(configure.fps, 120);
    auto pending = displaySnapshot();
    pending.insert("pendingDisplayId", 1);
    pending.insert("switchGeneration", 12);
    pending.insert("firstFrame", 0);
    replyDisplay(transport, pending);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPresent) + "12,0\n");
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    auto applied = displaySnapshot();
    applied.insert("videoWidth", 2560);
    applied.insert("videoHeight", 1440);
    applied.insert("videoFps", 120);
    applied.insert("switchGeneration", 12);
    replyDisplay(transport, applied);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).toBool(), true);
    QCOMPARE(finished.first().at(1).toBool(), false);

    QVERIFY(display.beginDisplaySwitch("1", {1920, 1080, 60}));
    display.beginPausedDisplaySwitch(true);
    display.beginPreparedVideoFormat(true);
    transport.reply(Channel::Display, {Status::CapabilityUnavailable});
    QCOMPARE(finished.size(), 2);
    QCOMPARE(finished.last().at(0).toBool(), false);
    QCOMPARE(finished.last().at(1).toBool(), true);
}

void SessionControlTests::preferHardwareChroma()
{
    FakeTransport transport;
    auto &display = transport.core.display();
    auto state = displaySnapshot();
    state.insert("videoFormat", AURORA_VF_AV1_MAIN8);
    state.insert("videoFormats", AURORA_VF_ALL);
    prepareDisplay(transport, state);
    const auto choose = [&](const QString &hdr) {
        const auto plan = display.planVideoFormat({}, {{"chroma", "444"}, {"hdr", hdr}}, {}, "chroma");
        return plan ? plan->format.format : 0u;
    };
    display.setVideoFormats(AURORA_VF_ALL, AURORA_VF_H265_REXT8_444);
    QCOMPARE(choose("off"), quint32(AURORA_VF_H265_REXT8_444));
    QCOMPARE(choose("on"), quint32(AURORA_VF_AV1_HIGH10_444));
    display.setVideoFormats(AURORA_VF_ALL);
    QCOMPARE(choose("off"), quint32(AURORA_VF_AV1_HIGH8_444));
}

void SessionControlTests::formatHostRejection()
{
    FakeTransport transport;
    transport.releaseNeedsReply = true;
    auto &display = transport.core.display();
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    auto state = displaySnapshot();
    state.insert("videoFormat", AURORA_VF_H264_MAIN);
    state.insert("videoFormats", AURORA_VF_H264_MAIN | AURORA_VF_H265_MAIN10 | AURORA_VF_AV1_MAIN10);
    prepareDisplay(transport, state);
    display.setVideoFormats(AURORA_VF_ALL);
    const auto plan = display.planVideoFormat({}, {{"hdr", "on"}}, {}, "hdr");
    QVERIFY(plan && display.beginDisplaySwitch("1", plan->format));
    auto rejection = state;
    rejection.insert("status", "mode-unavailable");
    QSet<quint32> attempted;
    for (int attempt = 0; attempt < 2; ++attempt) {
        QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPause));
        display.beginPausedDisplaySwitch(true);
        display.beginPreparedVideoFormat(true);
        const auto vf = transport.request(Channel::Display).display.format;
        QVERIFY(vf && !attempted.contains(vf));
        attempted.insert(vf);
        replyDisplay(transport, rejection);
        QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
        QVERIFY(!transport.busy(Channel::Display));
        display.confirmDisplayRelease(true);
        if (!attempt) {
            QVERIFY(finished.isEmpty());
            QVERIFY(transport.busy(Channel::Display));
            QCOMPARE(transport.request(Channel::Display).display.operation, QString("list"));
            replyDisplay(transport, state);
        }
    }
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.first()[0].toBool());
    QVERIFY(!display.switchActive());
    QCOMPARE(transport.restoreAttempts, 0);
}

void SessionControlTests::formatPriorityAndRelease()
{
    for (const bool hdrLast : {false, true}) {
        FakeTransport transport;
        transport.releaseNeedsReply = true;
        auto &display = transport.core.display();
        QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
        QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
        auto state = displaySnapshot();
        state.insert("videoFormat", AURORA_VF_H264_MAIN);
        state.insert("videoFormats", AURORA_VF_H264_MAIN | AURORA_VF_H265_MAIN10 |
                     AURORA_VF_H265_REXT10_444 | AURORA_VF_H264_HIGH8_444);
        prepareDisplay(transport, state);
        display.setVideoFormats(AURORA_VF_ALL);
        const auto plan = display.planVideoFormat({}, {{"hdr", "on"}, {"chroma", "444"}}, {},
                                                  hdrLast ? "hdr" : "chroma");
        QVERIFY(plan && display.beginDisplaySwitch("1", plan->format));
        display.beginPausedDisplaySwitch(true);
        display.beginPreparedVideoFormat(false);
        display.beginPreparedVideoFormat(true);
        const auto actual = transport.request(Channel::Display).display;
        QCOMPARE(actual.format, quint32(hdrLast ? AURORA_VF_H265_MAIN10 : AURORA_VF_H264_HIGH8_444));
        QCOMPARE(actual.chroma, hdrLast ? 420 : 444);
        state.insert("status", "mode-unavailable");
        replyDisplay(transport, state);
        display.confirmDisplayRelease(false);
        QVERIFY(finished.isEmpty());
        display.confirmDisplayRelease(false);
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first()[0].toBool());
        QCOMPARE(transport.commands.count(QByteArray(StreamSession::DisplayRelease)), 2);
        QVERIFY(!display.state().value("canConfigure").toBool());
        QVERIFY(!display.requestDisplay("select", "2"));
        QVERIFY(stopped.isEmpty());
        QCOMPARE(transport.restoreAttempts, 0);
    }
    FakeTransport transport;
    auto &display = transport.core.display();
    auto state = displaySnapshot();
    state.insert("videoFormat", AURORA_VF_H265_REXT10_444);
    state.insert("videoFormats", AURORA_VF_H265_REXT10_444 | AURORA_VF_H264_MAIN);
    prepareDisplay(transport, state);
    display.setVideoFormats(AURORA_VF_ALL);
    const auto down = display.planVideoFormat({{"chroma", "444"}}, {{"chroma", "420"}}, {}, "chroma");
    QVERIFY(down && !down->alreadyCurrent);
    QCOMPARE(down->format.format, quint32(AURORA_VF_H264_MAIN));
    QCOMPARE(down->format.chroma, 420);
}

void SessionControlTests::formatRetryAndResize()
{
    FakeTransport transport;
    auto &display = transport.core.display();
    auto state = displaySnapshot();
    state.insert("videoFormat", AURORA_VF_H264_MAIN);
    state.insert("videoFormats", AURORA_VF_H264_MAIN | AURORA_VF_H265_MAIN10 | AURORA_VF_AV1_MAIN10);
    prepareDisplay(transport, state);
    display.setVideoFormats(AURORA_VF_ALL);
    display.setPresentedVideoFormat(AURORA_VF_H265_MAIN10);
    QVERIFY(!display.availableVideoFormats());
    display.setPresentedVideoFormat(AURORA_VF_H264_MAIN);
    const auto plan = display.planVideoFormat({}, {{"hdr", "on"}}, {}, "hdr");
    QVERIFY(plan && plan->format.format);
    QVERIFY(display.beginDisplaySwitch("1", plan->format));
    display.beginPausedDisplaySwitch(true);
    const auto first = transport.commands.last();
    display.beginPreparedVideoFormat(false);
    QVERIFY(transport.commands.last() != first);
    QVERIFY(transport.commands.last().startsWith(QByteArray(StreamSession::VideoFormatPrepare) + "1920,1080,60,420,"));
    QVERIFY(!transport.busy(Channel::Display));
    display.beginPreparedVideoFormat(false);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    QVERIFY(display.beginDisplaySwitch("1", plan->format));
    display.beginPausedDisplaySwitch(true);
    QCOMPARE(transport.commands.last(), first);
    display.reset();
    QVERIFY(display.requestDisplay("list"));
    replyDisplay(transport, state);
    display.setVideoFormats(AURORA_VF_ALL);
    QVERIFY(display.beginDisplaySwitch("1", {2560, 1440, 60}));
    display.beginPausedDisplaySwitch(true);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) + "2560,1440,60,420,1\n");
    display.beginPreparedVideoFormat(true);
    QCOMPARE(transport.request(Channel::Display).display.format, quint32(AURORA_VF_H264_MAIN));
    auto pending = state;
    pending.insert("status", "pending");
    pending.insert("pendingDisplayId", 1);
    pending.insert("switchGeneration", 45);
    pending.insert("firstFrame", 70);
    replyDisplay(transport, pending);
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1500);
    // A contradictory commit must restore the old size and VF behind the barrier.
    state.insert("switchGeneration", 45);
    replyDisplay(transport, state);
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) + "1920,1080,60,420,1\n");
    display.beginPreparedVideoFormat(true);
    QCOMPARE(transport.request(Channel::Display).display.width, 1920);
    QCOMPARE(transport.request(Channel::Display).display.format, quint32(AURORA_VF_H264_MAIN));
    QCOMPARE(transport.restoreAttempts, 0);
}

void SessionControlTests::displayVideoFormats()
{
    for (bool success : {true, false}) {
        FakeTransport transport;
        transport.releaseNeedsReply = true;
        auto &display = transport.core.display();
        QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
        QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
        auto inventory = displaySnapshot();
        inventory.insert("videoFormat", AURORA_VF_H264_HIGH8_444);
        prepareDisplay(transport, inventory);
        const QVariantMap current{{"hdr", "off"}, {"chroma", "444"}};
        const QVariantMap requested{{"hdr", "on"}, {"chroma", "444"}};
        const auto plan = [&](const QString &key) { return display.planVideoFormat(current, requested, {}, key); };
        QVERIFY(!plan("hdr"));
        inventory.insert("videoFormats", AURORA_VF_H264_HIGH8_444 | AURORA_VF_H265_MAIN10 | AURORA_VF_AV1_HIGH10_444);
        QVERIFY(display.requestDisplay("list"));
        replyDisplay(transport, inventory);
        QVERIFY(!plan("hdr"));
        display.setVideoFormats(AURORA_VF_H264_HIGH8_444 | AURORA_VF_H265_MAIN10);
        QVERIFY(plan("hdr") && plan("chroma"));
        QCOMPARE(plan("hdr")->format.format, quint32(AURORA_VF_H265_MAIN10));
        QCOMPARE(plan("chroma")->format.format, quint32(AURORA_VF_H264_HIGH8_444));
        display.setVideoFormats(AURORA_VF_ALL);
        const auto target = plan("hdr");
        QVERIFY(target && !target->alreadyCurrent);
        QCOMPARE(target->format.format, quint32(AURORA_VF_AV1_HIGH10_444));
        QVERIFY(display.beginDisplaySwitch(target->displayId, target->format));
        display.beginPausedDisplaySwitch(true);
        const auto present = [&](quint32 vf, int generation) {
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) +
                     "1920,1080,60,444," + QByteArray::number(vf) + '\n');
            display.beginPreparedVideoFormat(true);
            const auto change = transport.request(Channel::Display).display;
            QCOMPARE(change.operation, QString("configure"));
            QCOMPARE(change.format, vf);
            QCOMPARE(change.chroma, 444);
            auto pending = inventory;
            pending.insert("status", "pending");
            pending.insert("pendingDisplayId", 1);
            pending.insert("switchGeneration", generation);
            pending.insert("firstFrame", 42);
            replyDisplay(transport, pending);
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPresent) +
                     QByteArray::number(generation) + ",42\n");
            QVERIFY(finished.isEmpty());
            QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1500);
        };
        present(AURORA_VF_AV1_HIGH10_444, 12);
        inventory.insert("switchGeneration", 12);
        if (success) inventory.insert("videoFormat", AURORA_VF_AV1_HIGH10_444);
        replyDisplay(transport, inventory);
        if (!success) {
            // Same geometry and sampling, but the wrong codec must roll back.
            present(AURORA_VF_H264_HIGH8_444, 13);
            inventory.insert("switchGeneration", 13);
            replyDisplay(transport, inventory);
        }
        QVERIFY(finished.isEmpty());
        display.confirmDisplayRelease(true);
        if (!success) {
            // The previous generation has been presented and released. Only
            // now may the next candidate be staged, after a fresh inventory.
            QVERIFY(finished.isEmpty());
            QCOMPARE(transport.request(Channel::Display).display.operation, QString("list"));
            replyDisplay(transport, inventory);
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPause));
            display.beginPausedDisplaySwitch(true);
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) + "1920,1080,60,420,512\n");
            display.beginPreparedVideoFormat(false);
            display.confirmDisplayRelease(true);
        }
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.first()[0].toBool(), success);
        QCOMPARE(transport.restoreAttempts, 0);
        QVERIFY(stopped.isEmpty());
    }
}

void SessionControlTests::displayChroma()
{
    for (const int target : {420, 444}) {
        const int original = target == 420 ? 444 : 420;
        FakeTransport transport;
        transport.releaseNeedsReply = true;
        auto &display = transport.core.display();
        QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
        QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
        const QVariantMap current{{"chroma", QString::number(original)}};
        const QVariantMap requested{{"chroma", QString::number(target)}};
        auto inventory = displaySnapshot();
        inventory.insert("canSetFps", true);
        prepareDisplay(transport, inventory);
        QVERIFY(!display.planVideoFormat(current, requested, {}, "chroma"));
        inventory.insert("canConfigureChroma", true);
        inventory.insert("videoChroma", "444");
        QVERIFY(display.requestDisplay("list"));
        replyDisplay(transport, inventory);
        QVERIFY(!display.state().contains("videoChroma"));
        QVERIFY(!display.planVideoFormat(current, requested, {}, "chroma"));
        inventory.insert("videoChroma", original);
        QVERIFY(display.requestDisplay("list"));
        replyDisplay(transport, inventory);
        QVERIFY(!display.planVideoFormat(current, {{"chroma", "422"}}, {}, "chroma"));
        const auto plan = display.planVideoFormat(current, requested, {}, "chroma");
        QVERIFY(plan && !plan->alreadyCurrent);
        QVERIFY(display.beginDisplaySwitch(plan->displayId, plan->format));
        QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPause));
        display.beginPausedDisplaySwitch(true);
        display.beginPreparedVideoFormat(false);
        QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
        display.confirmDisplayRelease(true);
        QCOMPARE(finished.size(), 1);
        QVERIFY(!finished.first()[0].toBool() && !finished.first()[1].toBool());
        finished.clear();

        QVERIFY(display.beginDisplaySwitch(plan->displayId, plan->format));
        display.beginPausedDisplaySwitch(true);
        const auto present = [&](int chroma, int generation) {
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::VideoFormatPrepare) +
                     "1920,1080,60," + QByteArray::number(chroma) + '\n');
            display.beginPreparedVideoFormat(true);
            const auto configure = transport.request(Channel::Display).display;
            QCOMPARE(configure.operation, QStringLiteral("configure"));
            QCOMPARE(configure.chroma, chroma);
            auto pending = inventory;
            pending.insert("status", "pending");
            pending.insert("pendingDisplayId", 1);
            pending.insert("switchGeneration", generation);
            pending.insert("firstFrame", 0);
            if (generation == 13) {
                auto stale = pending;
                stale.insert("status", "busy");
                stale.insert("switchGeneration", 12);
                const auto commands = transport.commands.size();
                replyDisplay(transport, stale);
                QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
                QCOMPARE(transport.commands.size(), commands);
                QCOMPARE(transport.request(Channel::Display).display.chroma, original);
            }
            replyDisplay(transport, pending);
            QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayPresent) +
                     QByteArray::number(generation) + ",0\n");
            QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
        };
        present(target, 12);
        const bool success = target == 444;
        inventory.insert("switchGeneration", 12);
        if (success) inventory.insert("videoChroma", target);
        replyDisplay(transport, inventory);
        if (!success) {
            present(original, 13);
            inventory.insert("switchGeneration", 13);
            replyDisplay(transport, inventory);
        }
        QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
        QVERIFY(finished.isEmpty());
        display.confirmDisplayRelease(true);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(finished.first()[0].toBool(), success);
        QVERIFY(!finished.first()[1].toBool());
        QCOMPARE(display.state().value("videoChroma").toInt(), success ? target : original);
        QVERIFY(stopped.isEmpty());
        QCOMPARE(transport.restoreAttempts, 0);
    }
}

void SessionControlTests::resolutionPresetsFollowDisplayAspect()
{
    using namespace AuroraDisplayControls;
    QCOMPARE(videoSizeForPreset(QSize(1920, 1200), resolutionPreset("1280x720")), QSize(1152, 720));
    QCOMPARE(videoSizeForPreset(QSize(3440, 1440), resolutionPreset("1920x1080")), QSize(2580, 1080));
    QCOMPARE(videoSizeForPreset(QSize(1080, 1920), resolutionPreset("2560x1440")), QSize(810, 1440));
    QCOMPARE(videoSizeForPreset(QSize(7680, 1440), resolutionPreset("3840x2160")), QSize(7680, 1440));

    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    auto snapshot = displaySnapshot();
    auto rows = snapshot.value("displays").toArray();
    auto primary = rows.at(0).toObject();
    primary.insert("width", 1920);
    primary.insert("height", 1200);
    rows.replace(0, primary);
    snapshot.insert("displays", rows);
    QVERIFY(display.requestDisplay("list"));
    replyDisplay(transport, snapshot);
    const QVariantMap requested{{"resolution", "1920x1080"}, {"fps", 60}};
    const auto resized = display.planVideoFormat({{"resolution", "host"}, {"fps", 60}}, requested, {});
    QVERIFY(resized && resized->format == (VideoFormat{1728, 1080, 60}));

    auto faster = requested;
    faster.insert("fps", 120);
    const auto rateOnly = display.planVideoFormat(requested, faster, {});
    QVERIFY(rateOnly && rateOnly->format == (VideoFormat{1920, 1080, 120}));
}

void SessionControlTests::displayReleaseResult_data()
{
    QTest::addColumn<QByteArray>("outcome");
    QTest::newRow("local-release-false") << QByteArray("local-false");
    QTest::newRow("pipe-acknowledged") << QByteArray("ack");
    QTest::newRow("pipe-denied") << QByteArray("deny");
    QTest::newRow("pipe-unconfirmed") << QByteArray("timeout");
}

void SessionControlTests::displayReleaseResult()
{
    QFETCH(QByteArray, outcome);
    FakeTransport transport;
    transport.releaseNeedsReply = outcome != "local-false";
    transport.acceptRelease = transport.releaseNeedsReply;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    auto pending = displaySnapshot();
    pending.insert("pendingDisplayId", 2);
    pending.insert("switchGeneration", 42);
    pending.insert("firstFrame", 7);
    replyDisplay(transport, pending);
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    if (transport.releaseNeedsReply) {
        QVERIFY(display.state().value("busy").toBool());
        QVERIFY(!transport.core.allowsPlaybackReplacement());
        if (outcome != "timeout")
            display.confirmDisplayRelease(outcome == "ack");
    }
    if (outcome == "ack")
        QVERIFY(stopped.isEmpty());
    else
        QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 3500);
    QVERIFY(!display.switchActive());
    display.confirmDisplayRelease(true);
    QVERIFY(!display.switchActive());
}

void SessionControlTests::displayRestoresFormatWhenPresentationFails()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    QVERIFY(!display.beginDisplaySwitch("", {2560, 1440, 120}));
    QVERIFY(!display.beginDisplaySwitch("01", {2560, 1440, 120}));
    QVERIFY(!display.beginDisplaySwitch("1", {2561, 1440, 120}));
    QVERIFY(transport.commands.isEmpty());

    QVERIFY(display.beginDisplaySwitch("1", {2560, 1440, 120}));
    display.beginPausedDisplaySwitch(true);
    display.beginPreparedVideoFormat(true);
    transport.acceptCommands = false;
    transport.canRestore = true;
    auto pending = displaySnapshot();
    pending.insert("pendingDisplayId", 1);
    pending.insert("switchGeneration", 12);
    pending.insert("firstFrame", 0);
    replyDisplay(transport, pending);
    QCOMPARE(transport.restoreAttempts, 0);
    QCOMPARE(stopped.size(), 0);
    QCOMPARE(finished.size(), 1);
    QVERIFY(!finished.first()[0].toBool());
    QVERIFY(!display.state().value("canConfigure").toBool());
    QVERIFY(!display.switchActive());
}

void SessionControlTests::displayBarriersTimeoutAndReset()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    QSignalSpy finished(&display, &DisplaySessionController::formatChangeFinished);
    QVERIFY(display.requestDisplay("select", "2"));
    QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 3200);
    QVERIFY(!display.switchActive());
    display.beginPausedDisplaySwitch(true);
    QVERIFY(!transport.busy(Channel::Display));

    QVERIFY(display.beginDisplaySwitch("1", {2560, 1440, 120}));
    display.beginPausedDisplaySwitch(true);
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 3200);
    QCOMPARE(finished.last().at(1).toBool(), true);
    QVERIFY(!transport.busy(Channel::Display));

    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    const auto token = transport.request(Channel::Display).token;
    transport.state.finishing = true;
    display.reset();
    QCOMPARE(transport.cancelled, QList<QUuid>{token});
    transport.reply(Channel::Display, {Status::Cancelled});
    QVERIFY(!display.switchActive());
    QVERIFY(!display.state().value("busy").toBool());
    QVERIFY(!display.state().contains("activeDisplayId"));
}

void SessionControlTests::displaySwitchDeadline()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    QSignalSpy stopped(&display, &DisplaySessionController::stopRequested);
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    const auto token = transport.request(Channel::Display).token;
    QTRY_COMPARE_WITH_TIMEOUT(stopped.size(), 1, 19000);
    QVERIFY(!display.switchActive());
    QCOMPARE(transport.cancelled, QList<QUuid>{token});
    QVERIFY(!transport.core.complete(Channel::Display, token, {Status::DisplayReported}));
    QCOMPARE(display.state().value("message").toString(), QStringLiteral("切换显示器超时，串流已结束。"));
}

void SessionControlTests::privacyModeAndDisplayRefresh()
{
    FakeTransport transport;
    transport.saved.insert("privacy-mode", "display-off");
    transport.core.initializePreferences(transport.saved);
    auto &privacy = transport.core.privacy();
    QSignalSpy saved(&privacy, &PrivacySessionController::preferenceChangeRequested);
    QVERIFY(transport.core.allowsPlaybackReplacement());
    privacy.refresh();
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyDisplayOff);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("display-off"));
    QVERIFY(transport.core.allowsPlaybackReplacement());
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(saved.size(), 1);
    privacy.setMode("off");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOff);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QVERIFY(transport.core.allowsPlaybackReplacement());
    replyDisplay(transport);
    transport.state.privacyDisplayOffAvailable = false;
    privacy.setMode("display-off");
    QVERIFY(!transport.busy(Channel::Privacy));
    privacy.setMode("off");
    QCOMPARE(saved.size(), 3);
}

void SessionControlTests::privacyDisplayRestorationSettles()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    auto &display = transport.core.display();
    auto restored = displaySnapshot();
    const auto outputs = restored.value("displays").toArray();
    auto secondary = outputs.at(1).toObject();
    secondary.insert("kind", "physical");
    restored.insert("displays", QJsonArray{outputs.at(0), secondary});
    auto primaryOnly = restored;
    primaryOnly.insert("displays", QJsonArray{outputs.at(0)});
    auto restoring = restored;
    secondary.insert("ready", false);
    secondary.insert("selectable", false);
    restoring.insert("displays", QJsonArray{outputs.at(0), secondary});

    privacy.setMode("display-off");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    // The inventory can still report the original active display when privacy is turned off.
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());
    privacy.setMode("off");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    replyDisplay(transport, primaryOnly);
    QVERIFY(display.needsService());

    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, restoring);
    QVERIFY(display.needsService());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());

    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, {{"status", "not-ready"}});
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());
    QCOMPARE(display.state().value("displays").toList().size(), 2);

    privacy.setMode("screensaver");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    QCOMPARE(transport.request(Channel::Display).display.operation, QStringLiteral("list"));
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport, restored);
    QVERIFY(display.needsService());
}

void SessionControlTests::privacyProtectionModesSwitchDirectly()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    privacy.setMode("screensaver");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOn);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    replyDisplay(transport);

    privacy.setMode("display-off");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyDisplayOff);
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("screensaver"));
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    auto virtualOnly = displaySnapshot(2);
    virtualOnly.insert("displays", QJsonArray{virtualOnly.value("displays").toArray().at(1)});
    replyDisplay(transport, virtualOnly);

    privacy.setMode("screensaver");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOn);
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("display-off"));
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("display-off"));
    QVERIFY(!privacy.message().isEmpty());

    QSignalSpy saved(&privacy, &PrivacySessionController::preferenceChangeRequested);
    privacy.setMode("screensaver");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOn);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Unavailable});
    QCOMPARE(saved.size(), 0);
    QCOMPARE(privacy.state().toMap().value("requestedMode").toString(), QStringLiteral("screensaver"));
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Privacy), 1200);
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyStatus);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Unavailable});
    QCOMPARE(saved.size(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Privacy), 1200);
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyStatus);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("screensaver"));
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().at(1).toString(), QStringLiteral("screensaver"));
    replyDisplay(transport);
}

void SessionControlTests::privacyTransitionIgnoresInventoryRequestedBeforeConfirmation()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    auto &privacy = transport.core.privacy();

    QVERIFY(display.requestDisplay("list"));
    const auto originalRead = transport.request(Channel::Display).token;
    privacy.setMode("display-off");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    QCOMPARE(transport.request(Channel::Display).token, originalRead);
    replyDisplay(transport);
    QVERIFY(transport.busy(Channel::Display));
    QVERIFY(transport.request(Channel::Display).token != originalRead);
    auto virtualOnly = displaySnapshot(2);
    virtualOnly.insert("displays", QJsonArray{virtualOnly.value("displays").toArray().at(1)});
    replyDisplay(transport, virtualOnly);
    QCOMPARE(display.state().value("displays").toList().size(), 1);

    QVERIFY(display.requestDisplay("list"));
    const auto whileClosed = transport.request(Channel::Display).token;
    privacy.setMode("off");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    replyDisplay(transport, virtualOnly);
    QVERIFY(transport.request(Channel::Display).token != whileClosed);
    replyDisplay(transport, displaySnapshot(0, "not-ready"));
    QCOMPARE(display.state().value("displays").toList().size(), 2);
    QVERIFY(display.state().value("activeDisplayId").toString().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Display), 1000);
    replyDisplay(transport);
    QCOMPARE(display.state().value("activeDisplayId").toString(), QStringLiteral("1"));
}

void SessionControlTests::privacyIgnoresLateSave()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    QVERIFY(privacy.requestAppearance("reset", {}));
    const auto old = transport.request(Channel::Privacy).token;
    privacy.revoke();
    QVERIFY(!privacy.busy());
    QVERIFY(!transport.deliver(Channel::Privacy, {Status::Accepted}));
    privacy.refresh();
    QVERIFY(!transport.core.complete(Channel::Privacy, old, {Status::AppearanceRefreshQueued}));
    QVERIFY(privacy.busy());
    QVERIFY(privacy.appearance().isEmpty());
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("screensaver"));
    QVERIFY(privacy.requestAppearance("reset", {}));
    transport.reply(Channel::Privacy, {Status::AppearanceReported});
    QCOMPARE(privacy.appearance().value("state").toString(), QStringLiteral("failed"));
}

void SessionControlTests::privacyAppearanceAndCancellation()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    QVERIFY(!privacy.requestAppearance("save", QUrl("https://example.invalid/image.png")));
    for (const auto *invalid : {"aurora-preset:0", "aurora-preset:9", "aurora-preset:01",
                                "aurora-preset:1&id=2", "aurora-preset:1?x", "aurora-preset:1#x",
                                "file:aurora-preset:1"})
        QVERIFY(!privacy.requestAppearance("save", QUrl(invalid)));
    for (int id = 1; id <= 8; ++id) {
        const auto token = QStringLiteral("aurora-preset:%1").arg(id);
        QVERIFY(privacy.requestAppearance("save", QUrl(token)));
        QCOMPARE(transport.request(Channel::Privacy).operation, Operation::AppearanceSave);
        QCOMPARE(transport.request(Channel::Privacy).appearanceFile, token);
        transport.reply(Channel::Privacy, {Status::Accepted});
    }
    QVERIFY(privacy.canEditAppearance());
    QVERIFY(privacy.requestAppearance("read", {}));
    QVERIFY(privacy.needsService());
    QVERIFY(!privacy.canEditAppearance());
    QCOMPARE(privacy.appearance().value("state").toString(), QStringLiteral("loading"));
    Result result{Status::AppearanceReported};
    result.appearanceImage = "YQ==";
    transport.reply(Channel::Privacy, result);
    QCOMPARE(privacy.appearance().value("state").toString(), QStringLiteral("ready"));
    QCOMPARE(privacy.appearance().value("image").toString(), QStringLiteral("data:image/png;base64,YQ=="));
    const auto local = QUrl::fromLocalFile("/example.png");
    QVERIFY(privacy.requestAppearance("save", local));
    QCOMPARE(transport.request(Channel::Privacy).appearanceFile, local.toLocalFile());
    transport.reply(Channel::Privacy, {Status::AppearanceRefreshQueued});
    QCOMPARE(privacy.appearance().value("state").toString(), QStringLiteral("saved"));
    QVERIFY(privacy.requestAppearance("reset", {}));
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::AppearanceReset);
    transport.reply(Channel::Privacy, {Status::TimedOut});
    QCOMPARE(privacy.appearance().value("state").toString(), QStringLiteral("unconfirmed"));

    QVERIFY(privacy.requestAppearance("read", {}));
    const auto appearanceToken = transport.request(Channel::Privacy).token;
    privacy.cancelAppearance();
    QCOMPARE(transport.cancelled, QList<QUuid>{appearanceToken});
    transport.reply(Channel::Privacy, {Status::Cancelled});
    QVERIFY(privacy.canEditAppearance());
    QVERIFY(!privacy.needsService());

    privacy.setMode("screensaver");
    const auto token = transport.request(Channel::Privacy).token;
    transport.state.finishing = true;
    privacy.revoke();
    const QList<QUuid> cancelled{appearanceToken, token};
    QCOMPARE(transport.cancelled, cancelled);
    QVERIFY(!transport.deliver(Channel::Privacy, {Status::Cancelled}));
    QVERIFY(privacy.appearance().isEmpty());
    QVERIFY(!privacy.state().toMap().contains("mode"));
}

void SessionControlTests::latestControlWins()
{
    FakeTransport transport;
    auto &privacy = transport.core.privacy();
    privacy.setMode("screensaver");
    privacy.setMode("display-off");
    privacy.setMode("off");
    QVERIFY(privacy.state().toMap().value("writable").toBool());
    QCOMPARE(privacy.state().toMap().value("requestedMode").toString(), QStringLiteral("off"));
    QCOMPARE(transport.sent(Channel::Privacy), 1);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOff);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("off"));
    QVERIFY(!privacy.state().toMap().contains("requestedMode"));
    privacy.setMode("screensaver");
    transport.reply(Channel::Privacy, {Status::TimedOut});
    QCOMPARE(privacy.state().toMap().value("fallbackMode").toString(), QStringLiteral("off"));
    QVERIFY(!privacy.state().toMap().contains("mode"));
    privacy.revoke();
    QVERIFY(!privacy.state().toMap().contains("fallbackMode"));

    auto &safety = transport.core.safety();
    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    state.safety->muteAvailable = true;
    transport.reply(Channel::Safety, state);
    safety.requestSafety("mute", true);
    safety.requestSafety("mute", false);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::MuteOn);
    state.safety->muted = true;
    transport.reply(Channel::Safety, state);
    QCOMPARE(safety.state().value("requested").toMap().value("muted").toBool(), false);
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Safety), 1100);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::MuteOff);
    state.safety->muted = false;
    transport.reply(Channel::Safety, state);
    QVERIFY(safety.state().value("requested").toMap().isEmpty());
}

void SessionControlTests::privacyEnableFeedback()
{
    const auto check = [](Result result, const QString &message, bool confirmedOff) {
        FakeTransport transport;
        auto &privacy = transport.core.privacy();
        QSignalSpy saved(&privacy, &PrivacySessionController::preferenceChangeRequested);
        privacy.setMode("screensaver");
        transport.reply(Channel::Privacy, result);
        QCOMPARE(privacy.message(), message);
        QCOMPARE(privacy.state().toMap().value("mode").toString(), confirmedOff ? QStringLiteral("off") : QString{});
        QCOMPARE(saved.size(), 0);
    };
    check({Status::PrivacyReported, PrivacyState::Off}, QStringLiteral("被控端当前无法开启隐私屏保，已保持关闭。"), true);
    check({Status::TimedOut}, QStringLiteral("隐私模式切换失败，请重试。"), false);
    check({Status::PrivacyReported, PrivacyState::Unavailable}, QStringLiteral("被控端当前无法控制隐私保护。"), false);
    check({Status::CapabilityUnavailable}, QStringLiteral("被控端当前无法控制隐私保护。"), false);
}

void SessionControlTests::privacyRetryAndUnsupported()
{
    FakeTransport transport;
    auto &privacy = transport.core.privacy();
    privacy.refresh();
    transport.reply(Channel::Privacy, {Status::TimedOut});
    QVERIFY(privacy.message().isEmpty());
    privacy.refresh();
    QCOMPARE(transport.sent(Channel::Privacy), 1);
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Privacy), 2, 1100);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Unavailable});
    QCOMPARE(privacy.message(), QStringLiteral("被控端当前无法控制隐私保护。"));
    QVERIFY(!privacy.state().toMap().contains("mode"));
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Privacy), 3, 2500);
    transport.reply(Channel::Privacy, {Status::CapabilityUnavailable});
    QVERIFY(privacy.state().isValid());
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::Privacy), 4, 2400);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Unsupported});
    privacy.refresh();
    QVERIFY(!transport.busy(Channel::Privacy));
    QVERIFY(!privacy.state().isValid());
    QVERIFY(transport.core.allowsPlaybackReplacement());
}

void SessionControlTests::privacyModeFailureDoesNotDisableStatus()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    privacy.setMode("display-off");
    transport.reply(Channel::Privacy, {Status::CapabilityUnavailable});
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Privacy), 1000);
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyStatus);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    privacy.setMode("screensaver");
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOn);
}

void SessionControlTests::virtualDisplayInventoryChangesUseHostCapabilities()
{
    FakeTransport transport;
    auto &display = transport.core.display();
    QVERIFY(display.requestDisplay("list"));
    replyDisplay(transport);
    QVERIFY(transport.core.allowsPlaybackReplacement());
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    replyDisplay(transport, {{"status", "busy"}});
    QCOMPARE(transport.commands.last(), QByteArray(StreamSession::DisplayRelease));
    QVERIFY(!display.switchActive());
    QVERIFY(display.requestDisplay("create"));
    replyDisplay(transport);
    QVERIFY(display.requestDisplay("remove", "2"));
    auto blocked = displaySnapshot();
    auto outputs = blocked.value("displays").toArray();
    auto virtualDisplay = outputs[1].toObject();
    virtualDisplay.insert("removable", false);
    outputs[1] = virtualDisplay;
    blocked.insert("displays", outputs);
    blocked.insert("canCreate", false);
    replyDisplay(transport, blocked);
    QVERIFY(!display.requestDisplay("create"));
    QVERIFY(!display.requestDisplay("remove", "2"));
}

void SessionControlTests::screensaverAllowsDisplayChanges()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    auto &privacy = transport.core.privacy();
    privacy.setMode("screensaver");
    QVERIFY(transport.core.allowsPlaybackReplacement());
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    replyDisplay(transport, displaySnapshot());

    QVERIFY(display.requestDisplay("create"));
    auto expanded = displaySnapshot();
    auto outputs = expanded.value("displays").toArray();
    auto extra = outputs[1].toObject();
    extra.insert("id", 3);
    outputs.append(extra);
    expanded.insert("displays", outputs);
    replyDisplay(transport, expanded);
    QVERIFY(display.requestDisplay("remove", "3"));
    replyDisplay(transport, displaySnapshot());
    QVERIFY(display.requestDisplay("select", "2"));
    display.beginPausedDisplaySwitch(true);
    replyDisplay(transport, displaySnapshot(2));
    QCOMPARE(display.state().value("activeDisplayId").toString(), QStringLiteral("2"));
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("screensaver"));
    QVERIFY(transport.core.allowsPlaybackReplacement());

    privacy.setMode("display-off");
    QVERIFY(!display.requestDisplay("create"));
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::DisplayOff});
    // A cached inventory may still advertise the old capabilities.
    replyDisplay(transport, displaySnapshot(1));
    QVERIFY(!display.requestDisplay("create"));
    QVERIFY(!display.requestDisplay("select", "2"));
    QVERIFY(!display.requestDisplay("remove", "2"));
    QVERIFY(transport.core.allowsPlaybackReplacement());
}

void SessionControlTests::screensaverRestoredAfterPlaybackReplacement()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &privacy = transport.core.privacy();
    transport.saved.insert("privacy-mode", "screensaver");
    privacy.setMode("screensaver");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    replyDisplay(transport);
    QVERIFY(transport.core.allowsPlaybackReplacement());

    transport.state.privacyAvailable = false;
    privacy.revoke();
    privacy.initializePreferences(transport.saved);
    transport.state.privacyAvailable = true;
    privacy.refresh();
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyStatus);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QCOMPARE(transport.request(Channel::Privacy).operation, Operation::PrivacyOn);
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::On});
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("screensaver"));
}

void SessionControlTests::idleServiceHonorsRefreshAndFeedbackDeadlines()
{
    FakeTransport transport;
    prepareDisplay(transport);
    auto &display = transport.core.display();
    auto &privacy = transport.core.privacy();
    auto &bitrate = transport.core.bitrate();
    auto &safety = transport.core.safety();
    transport.state.liveBitrateSupported = true;
    bitrate.refresh();
    replyBitrate(transport, Status::BitrateReported, 10000, 1);
    QCOMPARE(bitrate.requestChange(15000, 10000), Change::Started);
    transport.reply(Channel::Bitrate, {Status::BitrateRejected});

    QVERIFY(display.requestDisplay("create"));
    replyDisplay(transport, displaySnapshot(1, "capacity"));
    privacy.setMode("screensaver");
    transport.reply(Channel::Privacy, {Status::PrivacyReported, PrivacyState::Off});
    QVERIFY(privacy.requestAppearance("save", QUrl::fromLocalFile("fixture.png")));
    transport.reply(Channel::Privacy, {Status::InvalidImage});

    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    state.safety->lockAvailable = true;
    transport.reply(Channel::Safety, state);
    replyGain(transport, 25);
    safety.requestSafety("lock-on-end", true);
    QVERIFY(transport.busy(Channel::Safety));
    Result rejected{Status::SafetyRejected};
    rejected.safety = state.safety;
    transport.reply(Channel::Safety, rejected);
    transport.acceptRequests = false;
    safety.requestAudioGain(30);

    const auto bitrateError = [&] {
        QVariantMap settings;
        bitrate.addSettings(settings);
        return settings.value("bitrateError").toString();
    };
    QVERIFY(!bitrateError().isEmpty());
    QVERIFY(!display.state().value("message").toString().isEmpty());
    QVERIFY(!privacy.message().isEmpty());
    QVERIFY(!privacy.appearance().value("message").toString().isEmpty());
    QVERIFY(!safety.state().value("message").toString().isEmpty());
    QVERIFY(!safety.audioGain().value("message").toString().isEmpty());
    QVERIFY(bitrate.needsService());
    QVERIFY(display.needsService());
    QVERIFY(privacy.needsService());
    QVERIFY(safety.needsService());
    const auto idleWait = transport.core.serviceWaitMs(6000);
    QVERIFY(idleWait > 16 && idleWait <= 4500);

    QElapsedTimer elapsed;
    elapsed.start();
    QTRY_VERIFY_WITH_TIMEOUT(bitrateError().isEmpty() && display.state().value("message").toString().isEmpty()
        && privacy.message().isEmpty() && privacy.appearance().value("message").toString().isEmpty()
        && safety.state().value("message").toString().isEmpty()
        && safety.audioGain().value("message").toString().isEmpty(), 5500);
    QVERIFY(elapsed.elapsed() >= 4400);
    QCOMPARE(privacy.state().toMap().value("mode").toString(), QStringLiteral("off"));
    QCOMPARE(safety.audioGain().value("confirmedValue").toInt(), 25);
}

void SessionControlTests::manualSafety()
{
    QCOMPARE(safetyArgument(Action::Sas, {}), QString("sas"));
    QVERIFY(safetyArgument(Action::Sas, 0).isEmpty());
    QCOMPARE(safetyReply("requested", Action::Sas).status, Status::Accepted);
    QCOMPARE(safetyReply("policy-disabled", Action::Sas).status, Status::SafetyPolicyDisabled);
    for (const auto action : {Action::Status, Action::GainStatus, Action::MuteOn, Action::Finish}) {
        QCOMPARE(safetyReply("requested", action).status, Status::Unconfirmed);
        QCOMPARE(safetyReply("policy-disabled", action).status, Status::Unconfirmed);
    }
    for (const auto *bad : {"requested ", "requested\n", "policy-disabled\n", "pending", "ok 0 1 0 1 1 1", ""})
        QCOMPARE(safetyReply(bad, Action::Sas).status, Status::Unconfirmed);

    FakeTransport transport;
    auto &safety = transport.core.safety();
    QSignalSpy saved(&safety, &SafetySessionController::preferenceChangeRequested);
    safety.initializePreferences({{"sas", "on"}});
    const auto click = [&] { safety.requestSafety("sas", true); };
    const auto message = [&] { return safety.state().value("sasMessage").toString(); };
    click();
    QVERIFY(!safety.state().value("sasAvailable").toBool());
    transport.state.sasAvailable = true;
    for (auto *required : {&transport.state.streaming, &transport.state.controlsAvailable,
                           &transport.state.activePlayback, &transport.state.safetyReadable}) {
        *required = false;
        click();
        QVERIFY(!safety.state().value("sasAvailable").toBool());
        *required = true;
    }
    transport.state.finishing = true;
    click();
    transport.state.finishing = false;
    safety.requestSafety("sas", false);
    QCOMPARE(transport.sent(Channel::Safety), 0);
    QVERIFY(safety.state().value("sasAvailable").toBool());
    safety.refresh();
    click();
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::Status);
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    transport.reply(Channel::Safety, state);
    replyGain(transport, 60);
    QVERIFY(!transport.busy(Channel::Safety));
    click();
    click();
    QCOMPARE(transport.sent(Channel::Safety), 2);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::Sas);
    transport.reply(Channel::Safety, safetyReply("requested", Action::Sas));
    QVERIFY(message().isEmpty());
    QVERIFY(safety.state().value("confirmed").toBool());
    QVERIFY(safety.state().value("requested").toMap().isEmpty());
    click();
    transport.reply(Channel::Safety, safetyReply("policy-disabled", Action::Sas));
    QCOMPARE(message(), QStringLiteral("被控电脑的系统策略未允许发送 Ctrl+Alt+Del。"));
    QTRY_VERIFY_WITH_TIMEOUT(message().isEmpty(), 5200);
    QCOMPARE(transport.sent(Channel::Safety), 3);
    for (auto code : {Status::TimedOut, Status::Unconfirmed, Status::SafetyPending, Status::SafetyRejected,
                      Status::SafetyFailed, Status::CapabilityUnavailable}) {
        click();
        transport.reply(Channel::Safety, {code});
        QVERIFY(!message().isEmpty());
        QVERIFY(!transport.busy(Channel::Safety));
        QVERIFY(!safety.state().value("unsupported").toBool());
        QVERIFY(safety.state().value("confirmed").toBool());
    }
    QVERIFY(saved.isEmpty());
    QCOMPARE(transport.sent(Channel::Safety), 9);
    safety.revoke();
    QVERIFY(message().isEmpty());
}

void SessionControlTests::safetyPreferencesAndFinish()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    QSignalSpy saved(&safety, &SafetySessionController::preferenceChangeRequested);
    transport.saved.insert("lock-on-end", "on");
    transport.core.initializePreferences(transport.saved);
    safety.refresh();
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::Status);
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{false, true, false, true, true, true, true};
    transport.reply(Channel::Safety, state);
    QCOMPARE(safety.state().value("starting").toBool(), true);
    QVERIFY(!safety.state().value("confirmed").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Safety), 1100);
    state.safety->starting = false;
    transport.reply(Channel::Safety, state);
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Safety), 1100);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::LockOn);
    state.safety->lockOnEnd = true;
    transport.reply(Channel::Safety, state);
    QCOMPARE(saved.size(), 0);
    safety.requestSafety("unknown", true);
    QVERIFY(!transport.busy(Channel::Safety));
    safety.requestSafety("mute", true);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::MuteOn);
    state.safety->muted = true;
    transport.reply(Channel::Safety, state);
    safety.requestSafety("restore-audio", false);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::RestoreOff);
    state.safety->restoreAudio = false;
    transport.reply(Channel::Safety, state);
    QCOMPARE(saved.size(), 2);
    QCOMPARE(saved.first().first().toString(), QStringLiteral("mute"));
    QCOMPARE(saved.last().last().toString(), QStringLiteral("off"));
    QVERIFY(!safety.finishSession());
    transport.state.activePlayback = false;
    transport.state.safetyReadable = false;
    transport.state.finishing = true;
    transport.state.safetyFinishAvailable = true;
    QVERIFY(safety.finishSession());
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::Finish);
    transport.reply(Channel::Safety, state);
    transport.reply(Channel::AudioGain, {Status::Cancelled});
    QVERIFY(!safety.busy());
}

void SessionControlTests::safetyReadsBackAfterLostWrite()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    QSignalSpy saved(&safety, &SafetySessionController::preferenceChangeRequested);
    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{false, true, false, true, true, true, false};
    transport.reply(Channel::Safety, state);
    safety.requestSafety("lock-on-end", true);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::LockOn);
    transport.reply(Channel::Safety, {Status::TimedOut});
    QVERIFY(!safety.state().value("confirmed").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::Safety), 1100);
    QCOMPARE(transport.request(Channel::Safety).safetyAction, Action::Status);
    state.safety->lockOnEnd = true;
    transport.reply(Channel::Safety, state);
    QCOMPARE(saved.size(), 1);
    QVERIFY(safety.state().value("requested").toMap().isEmpty());
    QVERIFY(!transport.busy(Channel::Safety));
}

void SessionControlTests::audioGainCoalescesAndReadsBack()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    QSignalSpy saved(&safety, &SafetySessionController::preferenceChangeRequested);
    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    transport.reply(Channel::Safety, state);
    QVERIFY(!safety.audioGain().value("writable").toBool());
    replyGain(transport, 25);
    QVERIFY(safety.audioGain().value("writable").toBool());
    safety.requestAudioGain(-1);
    safety.requestAudioGain(101);
    QVERIFY(!transport.busy(Channel::AudioGain));
    safety.requestAudioGain(30);
    safety.requestAudioGain(40);
    safety.requestAudioGain(100);
    QCOMPARE(transport.request(Channel::AudioGain).audioGain.value(), 30);
    QCOMPARE(safety.audioGain().value("value").toInt(), 100);
    QVERIFY(safety.hasPendingAudioGainWrite());
    transport.reply(Channel::AudioGain, {Status::TimedOut});
    QCOMPARE(transport.request(Channel::AudioGain).safetyAction, Action::GainStatus);
    QVERIFY(safety.audioGain().value("writable").toBool());
    safety.requestAudioGain(0);
    replyGain(transport, 30);
    QCOMPARE(transport.request(Channel::AudioGain).audioGain.value(), 0);
    replyGain(transport, 0);
    QCOMPARE(safety.audioGain().value("value").toInt(), 0);
    QVERIFY(!safety.hasPendingAudioGainWrite());
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().last().toString(), QStringLiteral("0"));
}

void SessionControlTests::audioGainCanReverseAnOutstandingWrite()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    transport.reply(Channel::Safety, state);
    replyGain(transport, 25);
    safety.requestAudioGain(90);
    safety.requestAudioGain(25);
    replyGain(transport, 90);
    QCOMPARE(transport.request(Channel::AudioGain).audioGain.value(), 25);
    replyGain(transport, 25);
    QVERIFY(!safety.hasPendingAudioGainWrite());
    QCOMPARE(safety.audioGain().value("confirmedValue").toInt(), 25);
}

void SessionControlTests::audioGainVerifiesLostAcknowledgment()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    QSignalSpy saved(&safety, &SafetySessionController::preferenceChangeRequested);
    safety.refresh();
    Result state{Status::SafetyReported};
    state.safety = SessionSafetyState{};
    transport.reply(Channel::Safety, state);
    replyGain(transport, 25);
    safety.requestAudioGain(30);
    transport.reply(Channel::AudioGain, {Status::TimedOut});
    QVERIFY(safety.hasPendingAudioGainWrite());
    QVERIFY(safety.audioGain().value("pending").toBool());
    QCOMPARE(safety.audioGain().value("confirmedValue").toInt(), 25);
    transport.reply(Channel::AudioGain, {Status::TimedOut});
    QVERIFY(safety.hasPendingAudioGainWrite());
    QTRY_VERIFY_WITH_TIMEOUT(transport.busy(Channel::AudioGain), 1100);
    replyGain(transport, 30);
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().last().toString(), QStringLiteral("30"));
    QCOMPARE(safety.audioGain().value("confirmedValue").toInt(), 30);
    QVERIFY(!safety.hasPendingAudioGainWrite());
}

void SessionControlTests::audioGainReadRetryAndRevoke()
{
    FakeTransport transport;
    auto &safety = transport.core.safety();
    safety.refresh();
    transport.reply(Channel::AudioGain, {Status::TimedOut});
    safety.refresh();
    QCOMPARE(transport.sent(Channel::AudioGain), 1);
    QTRY_COMPARE_WITH_TIMEOUT(transport.sent(Channel::AudioGain), 2, 1100);
    const auto safetyToken = transport.request(Channel::Safety).token;
    const auto gainToken = transport.request(Channel::AudioGain).token;
    transport.state.finishing = true;
    safety.revoke();
    const QList<QUuid> cancelled{safetyToken, gainToken};
    QCOMPARE(transport.cancelled, cancelled);
    transport.reply(Channel::Safety, {Status::Cancelled});
    transport.reply(Channel::AudioGain, {Status::Cancelled});
    QVERIFY(!safety.busy());
    QVERIFY(!safety.audioGain().value("available").toBool());
}

QTEST_GUILESS_MAIN(SessionControlTests)
#include "SessionControlTests.moc"
