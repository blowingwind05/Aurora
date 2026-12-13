// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionSession.h"
#include "HostCompanionServer.h"
#include "StreamIdentity.h"
#include "SessionSupervisor.h"
#include <QWindow>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace Aurora;
using namespace Aurora::Host;
using namespace Aurora::Session;

class CompanionEndToEndTest : public QObject {
    Q_OBJECT
private slots:
    void localizedConnectionError() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        auto store = createNativeSecretStore(dir.path());
        QVERIFY(store);
        // An empty pin and identity make each start fail synchronously.
        CompanionSession session("127.0.0.1", 43827, {}, {}, {}, *store, {}, {});
        for (int attempt = 0; attempt < 2; ++attempt) {
            QTest::ignoreMessage(QtWarningMsg, "Companion connection failed: Missing companion endpoint, certificate pin or client identity");
            session.start(true, true);
            QCOMPARE(session.clipboardMessage(), QStringLiteral("无法连接到被控端辅助服务"));
            QCOMPARE(session.unlockMessage(), QStringLiteral("无法连接到被控端辅助服务"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(session.clipboardMessage().isEmpty() && session.unlockMessage().isEmpty(), 5500);
    }
    void pairedPlayback_data() {
        QTest::addColumn<bool>("reject");
        QTest::addColumn<bool>("acknowledge");
        QTest::addColumn<bool>("focusSupported");
        QTest::addColumn<bool>("curtain");
        QTest::newRow("delivered") << false << true << false << false;
        QTest::newRow("unacknowledged") << false << false << false << false;
        QTest::newRow("rejected") << true << true << false << false;
        QTest::newRow("password-focused") << false << true << true << false;
        QTest::newRow("curtain") << false << true << true << true;
    }
    void pairedPlayback() {
        QFETCH(bool, reject);
        QFETCH(bool, acknowledge);
        QFETCH(bool, focusSupported);
        QFETCH(bool, curtain);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir fixtures(QStringLiteral(TLS_FIXTURES));
        auto pem = [&](const QString &name) {
            QFile file(fixtures.filePath(name));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
        };
        const auto layout = HostLayout::forDirectories(HostPlatform::Windows, dir.path(), dir.path());
        QVERIFY(layout);
        QVERIFY(QDir().mkpath(QFileInfo(layout->certificateFile()).absolutePath()));
        QVERIFY(QFile::copy(fixtures.filePath("pinned-cert.pem"), layout->certificateFile()));
        QVERIFY(QFile::copy(fixtures.filePath("pinned-key.pem"), layout->privateKeyFile()));
        const auto pin = QSslCertificate(pem("pinned-cert.pem")).digest(QCryptographicHash::Sha256);
        const auto cert = pem("other-cert.pem");
        const QJsonObject paired{{"cert", QString::fromLatin1(cert)}};
        QFile state(layout->stateFile());
        QVERIFY(state.open(QIODevice::WriteOnly));
        QVERIFY(state.write(QJsonDocument(QJsonObject{{"root", QJsonObject{{"named_devices", QJsonArray{paired}}}}}).toJson()) > 0);
        state.close();

        QFile portable(dir.filePath("portable.dat"));
        QVERIFY(portable.open(QIODevice::WriteOnly));
        portable.close();
        QSettings settings(dir.filePath("Moonlight Game Streaming Project/Moonlight.ini"), QSettings::IniFormat);
        settings.setValue("certificate", cert);
        settings.setValue("key", pem("other-key.pem"));
        settings.sync();
        const auto identity = Stream::readControllerIdentity(dir.filePath("AuroraStream.exe"));
        QVERIFY(identity);
        QString hostText = "initial remote", localText;
        const auto receipt = dir.filePath("worker-received-input");
        const auto wakeReceipt = dir.filePath("worker-received-wake");
        bool relocked = false;
        int reads = 0, writes = 0, lockQueries = 0;
        HostCompanionServer server(*layout, dir.path(), {
            [&](QString &text) { ++reads; text = hostText; return QString{}; },
            [&](const QString &text) { ++writes; hostText = text; return QString{}; }, {},
            [&](bool &value, bool &supported) { ++lockQueries; value = relocked || !QFileInfo::exists(receipt); supported = true; return QString{}; },
            [&]() -> std::optional<bool> {
                if (!focusSupported) return std::nullopt;
                return !curtain || QFileInfo::exists(wakeReceipt);
            }
        });
        QString error;
        QVERIFY2(server.start(error, QHostAddress::LocalHost, 0, pin), qPrintable(error));
        CompanionClient probe("127.0.0.1", server.serverPort(), pin, *identity);
        probe.start();
        QTRY_VERIFY(probe.isReady());
        QJsonArray features;
        probe.capabilities([&](QJsonObject caps, QString err) {
            QVERIFY(err.isEmpty());
            features = caps.value("features").toArray();
        });
        QTRY_VERIFY(features.contains("clipboard") && features.contains("lockState"));
        probe.stop();

        auto store = createNativeSecretStore(dir.path());
        const DeviceSecretKey key{"tailnet", 42, "peer"};
        const auto password = QUuid::createUuid().toRfc4122().toHex();
        QVERIFY(store && store->savePassword(key, password));
        const auto worker = dir.filePath("AuroraStream.exe");
        QVERIFY(QFile::copy(QStringLiteral(SESSION_FAKE_CHILD), worker));
        qputenv("AURORA_TEST_STREAM_ENDPOINT", "127.0.0.1:48989");
        qputenv("AURORA_TEST_STREAM_LAUNCHED", QFile::encodeName(dir.filePath("started")));
        qputenv("AURORA_TEST_STREAM_MODE", "companion");
        qputenv("AURORA_TEST_UNLOCK_RECEIPT", QFile::encodeName(receipt));
        qputenv("AURORA_TEST_WAKE_RECEIPT", QFile::encodeName(wakeReceipt));
        qputenv("AURORA_TEST_UNLOCK_PREFIX", focusSupported ? StreamSession::UnlockDirectInputPrefix : StreamSession::UnlockWindowsInputPrefix);
        qputenv("AURORA_TEST_UNLOCK_DIGEST", reject ? QByteArray{} : QCryptographicHash::hash(password, QCryptographicHash::Sha256).toHex());

        QWindow window;
        window.resize(480, 320);
        window.show();
        SessionSupervisor playback(worker);
        QSignalSpy prepared(&playback, &SessionSupervisor::prepared);
        const auto attempt = playback.prepare({1, QStringLiteral("f43a3fe0-27f6-46b3-8c38-758349e23db1"),
            "Companion test", DirectRoute{QHostAddress::LocalHost, 48989}});
        QTRY_COMPARE(prepared.size(), 1);
        QVERIFY(!playback.sendUnlockInput(password));
        SessionView view;
        view.owner = &window;
        view.viewport = QRect(0, 0, 480, 320);
        QVERIFY(playback.start({attempt, 1, {}, pin}, view));
        QTRY_COMPARE(playback.phase(), SessionSupervisor::Phase::Streaming);
        QCOMPARE(playback.companionPort(), quint16(43827));

        int handoffs = 0, wakes = 0;
        bool matches = false;
        CompanionSession session("127.0.0.1", server.serverPort(), pin, *identity, {
            [&](QString &out, bool &hidden) { out = localText; hidden = false; return QString{}; },
            [&](const QString &in) {
                localText = in;
                session.clipboard().notifyLocalClipboardChanged();
                return QString{};
            }
        }, *store, key, [&](const QByteArray &secret, UnlockInputMode mode) {
            ++handoffs;
            matches = secret == password;
            return playback.sendUnlockInput(secret, mode);
        }, [&] {
            ++wakes;
            return playback.sendUnlockWake();
        });
        QSignalSpy acknowledgments(&playback, &SessionSupervisor::unlockInputAcknowledged);
        if (acknowledge)
            connect(&playback, &SessionSupervisor::unlockInputAcknowledged, &session, &CompanionSession::acknowledgeUnlockInput);
        connect(&playback, &SessionSupervisor::unlockWakeAcknowledged, &session, &CompanionSession::acknowledgeUnlockWake);
        QStringList displayed;
        bool verifiedUnlock = false;
        const int expectedQueries = reject ? 1 : curtain ? 3 : 2;
        connect(&session, &CompanionSession::stateChanged, &session, [&] {
            displayed.append(session.unlockMessage());
            verifiedUnlock |= lockQueries == expectedQueries && displayed.last().isEmpty();
        });
        if (!reject) {
            const auto success = QStringLiteral("远端桌面已解锁");
            QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral("^Companion auto-unlock: \"%1\"$").arg(success)));
        }
        session.start(true, true);
        QTRY_COMPARE(localText, hostText);
        QCOMPARE(writes, 0);
        QCOMPARE(handoffs, 0);
        QCOMPARE(lockQueries, 0);
        session.setVideoReady(playback.videoReady());
        QTRY_COMPARE(handoffs, 1);
        QTRY_COMPARE(acknowledgments.count(), 1);
        QCOMPARE(acknowledgments.first().first().toBool(), !reject);
        QVERIFY(matches);
        localText = "from controller";
        session.clipboard().notifyLocalClipboardChanged();
        QTRY_COMPARE(hostText, localText);
        QCOMPARE(writes, 1);
        hostText = "from host";
        session.clipboard().syncNow();
        QTRY_COMPARE(localText, hostText);
        if (reject) {
            QTRY_COMPARE(session.unlockMessage(), QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送"));
            QTRY_VERIFY_WITH_TIMEOUT(session.unlockMessage().isEmpty(), 5500);
        } else {
            QTRY_VERIFY(verifiedUnlock);
            QCOMPARE(session.unlockMessage(), QString{});
        }
        QCOMPARE(QFileInfo(receipt).size(), qint64(reject ? 0 : 1));
        relocked = true;
        session.setPreferences(true, true);
        server.clearGrants(); // Reconnect and re-negotiate both capabilities on the same session.
        const auto prior = reads;
        QTRY_VERIFY(reads > prior && session.clipboard().available());
        QVERIFY(!displayed.contains(QStringLiteral("已自动解锁远端桌面")));
        QVERIFY(!displayed.contains(QStringLiteral("远端桌面已解锁")));
        QCOMPARE(lockQueries, expectedQueries);
        QCOMPARE(handoffs, 1);
        QCOMPARE(wakes, curtain ? 1 : 0);
        QCOMPARE(QFileInfo::exists(wakeReceipt), curtain);
        QCOMPARE(writes, 1);
        playback.requestStop();
        QTRY_COMPARE(playback.phase(), SessionSupervisor::Phase::Idle);
        QVERIFY(!playback.sendUnlockInput(password));
    }
};
QTEST_MAIN(CompanionEndToEndTest)
#include "CompanionEndToEndTest.moc"
