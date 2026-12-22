// SPDX-License-Identifier: GPL-3.0-only
#include "CompanionSession.h"
#include "HostCompanionServer.h"
#include "StreamIdentity.h"
#include "SessionSupervisor.h"
#include <QWindow>
#include <QQueue>
#include <QDeadlineTimer>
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
    void richClipboard_data() {
        QTest::addColumn<int>("delay");
        QTest::newRow("local") << 0;
        QTest::newRow("80ms-rtt") << 40;
    }

    void richClipboard() {
        QFETCH(int, delay);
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
        struct Board {
            int revision = 1;
            std::unique_ptr<QMimeData> data = std::make_unique<QMimeData>();
            Materialize paste;
            std::function<void()> written;
            std::weak_ptr<ClipboardEndpoint> live;
            auto factory() {
                return [this] {
                    auto endpoint = std::make_shared<ClipboardEndpoint>(ClipboardAccess{
                        [this] { return qint64(revision); },
                        [this] { return data.get(); },
                        [this](QMimeData *value) { ++revision; data.reset(value); if (written) written(); },
                        [](const QMimeData *) { return false; },
                        [this](const QList<ClipboardEntry> &,const QByteArray &,Materialize fetch) {
                            ++revision; paste = std::move(fetch); return true;
                        }});
                    live = endpoint;
                    return endpoint;
                };
            }
            void changed() {
                ++revision;
                if (auto endpoint = live.lock(); endpoint && endpoint->wake) endpoint->wake();
            }
        } controller, host;
        auto platform = nativeCompanionPlatform();
        platform.lockState = [](bool &locked,bool &supported) { locked=false; supported=true; return QString{}; };
        platform.clipboardEndpoint = host.factory();
        HostCompanionServer server(*layout, dir.path(), platform);
        QString error;
        QVERIFY2(server.start(error, QHostAddress::LocalHost, 0, pin), qPrintable(error));
        auto store = createNativeSecretStore(dir.path());
        QVERIFY(store);
        LocalClipboardAdapter local{};
        local.endpoint = controller.factory();
        // Delay encrypted traffic on both control and bulk connections.
        controller.data->setText("private controller snapshot");
        host.data->setText("private host snapshot");
        QTcpServer link;
        QVERIFY(link.listen(QHostAddress::LocalHost,0));
        int connections = 0;
        int peak = 0;
        qint64 queued = 0;
        connect(&link, &QTcpServer::newConnection, &link, [&] {
            ++connections;
            auto *front = link.nextPendingConnection();
            auto *back = new QTcpSocket(front);
            auto forward = [&](QTcpSocket *source, QTcpSocket *target) {
                // Individual single-shot timers may fire out of order. TCP cannot.
                auto packets = std::make_shared<QQueue<QPair<QDeadlineTimer,QByteArray>>>();
                auto timer = new QTimer(target);
                timer->setTimerType(Qt::PreciseTimer);
                timer->setInterval(1);
                connect(source, &QTcpSocket::readyRead, target, [&,source,packets,timer] {
                    auto bytes = source->readAll();
                    queued += bytes.size();
                    peak = qMax(peak,int(queued));
                    packets->enqueue(qMakePair(QDeadlineTimer(delay,Qt::PreciseTimer),std::move(bytes)));
                    if (!timer->isActive()) timer->start();
                });
                connect(timer,&QTimer::timeout,target,[&,packets,target,timer] {
                    while (!packets->isEmpty() && packets->head().first.hasExpired()) {
                        const auto next = packets->dequeue();
                        queued -= next.second.size();
                        if (target->state()==QAbstractSocket::ConnectedState) target->write(next.second);
                    }
                    if (packets->isEmpty()) timer->stop();
                });
                // Preserve already queued HTTP body bytes before forwarding FIN.
                connect(source,&QTcpSocket::disconnected,target,[target,packets,timer] {
                    if (packets->isEmpty()) target->disconnectFromHost();
                    else connect(timer,&QTimer::timeout,target,[target,packets] {
                        if (packets->isEmpty()) target->disconnectFromHost();
                    });
                });
            };
            forward(front,back);
            forward(back,front);
            back->connectToHost(QHostAddress::LocalHost,server.serverPort());
        });
        CompanionSession session("127.0.0.1",delay ? link.serverPort() : server.serverPort(),pin,*identity,local,*store,{},{});
        session.setVideoReady(true);
        session.start(true,false);
        QTRY_VERIFY(!controller.live.expired() && !host.live.expired());
        QTest::qWait(300);
        QCOMPARE(controller.data->text(),QString("private controller snapshot"));
        QCOMPARE(host.data->text(),QString("private host snapshot"));
        const auto forward = QStringLiteral("多字节\n🎬");
        controller.data->setText(forward);
        controller.changed();
        QTRY_COMPARE(host.data->text(),forward);
        host.data = std::make_unique<QMimeData>();
        host.data->setText("back");
        host.changed();
        QTRY_COMPARE(controller.data->text(),QString("back"));
        QImage pixels(2240,2000,QImage::Format_RGBA8888);
        QRandomGenerator random(53);
        for (int y=0;y<pixels.height();++y)
            random.fillRange(reinterpret_cast<quint32*>(pixels.scanLine(y)),pixels.width());
        QElapsedTimer elapsed;
        elapsed.start();
        host.data = std::make_unique<QMimeData>();
        host.data->setImageData(pixels);
        host.changed();
        auto waitImage = [&](Board &receiver) {
            // Run a real event loop. QTRY_* sleeps between event turns and throttles TCP.
            QEventLoop loop;
            receiver.written = [&loop]{loop.quit();};
            QTimer::singleShot(20000, &loop, &QEventLoop::quit);
            loop.exec();
            receiver.written = {};
            QVERIFY(receiver.data->hasImage());
            QCOMPARE(receiver.data->imageData().value<QImage>().convertToFormat(pixels.format()),pixels);
        };
        waitImage(controller);
        qInfo() << "Reverse screenshot ms" << elapsed.elapsed();
        pixels.setPixel(0,0,qRgb(40,60,90));
        controller.data = std::make_unique<QMimeData>();
        controller.data->setImageData(pixels);
        elapsed.restart();
        controller.changed();
        waitImage(host);
        qInfo() << "Forward screenshot ms" << elapsed.elapsed();
        if (delay) QCOMPARE(connections, 3);
        QByteArray bytes(18*1024*1024+35,'X');
        QFile original(dir.filePath("bulk.dat"));
        QVERIFY(original.open(QIODevice::WriteOnly));
        QCOMPARE(original.write(bytes),qint64(bytes.size()));
        original.close();
        controller.data = std::make_unique<QMimeData>();
        controller.data->setUrls({QUrl::fromLocalFile(original.fileName())});
        controller.changed();
        QTRY_VERIFY(bool(host.paste));
        QTest::qWait(200);
        if (delay) QCOMPARE(connections, 3); // No PUT before paste.
        elapsed.restart();
        auto paths = host.paste();
        qInfo() << "Forward file ms" << elapsed.elapsed() << "peak delayed bytes" << peak;
        if (delay) QVERIFY(peak > 1024 * 1024);
        QCOMPARE(paths.size(),1);
        QFile saved(paths.first());
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(),bytes);
        saved.close();
        if (delay) QCOMPARE(connections, 4);

        host.data = std::make_unique<QMimeData>();
        host.data->setUrls({QUrl::fromLocalFile(original.fileName())});
        host.changed();
        QTRY_VERIFY(bool(controller.paste));
        if (delay) QCOMPARE(connections, 4);
        const auto downloaded = controller.paste();
        QCOMPARE(downloaded.size(),1);
        QFile received(downloaded.first());
        QVERIFY(received.open(QIODevice::ReadOnly));
        QCOMPARE(received.readAll(),bytes);
        received.close();
        if (delay) QCOMPARE(connections, 5);

        // Even tiny PNGs use an independent TLS connection in each direction.
        pixels = QImage(8,8,QImage::Format_RGBA8888);
        pixels.fill(Qt::red);
        controller.data = std::make_unique<QMimeData>();
        controller.data->setImageData(pixels);
        controller.changed();
        waitImage(host);
        pixels.fill(Qt::blue);
        host.data = std::make_unique<QMimeData>();
        host.data->setImageData(pixels);
        host.changed();
        waitImage(controller);
        if (delay) QCOMPARE(connections, 7);

        if (delay) {
            // Replace an offer during the GET handshake, before the delayed
            // server can return the image. The same control socket must survive.
            pixels.fill(Qt::green);
            host.data = std::make_unique<QMimeData>();
            host.data->setImageData(pixels);
            host.changed();
            QTRY_COMPARE(connections, 8);
            controller.data = std::make_unique<QMimeData>();
            controller.data->setText("superseded");
            controller.changed();
            QTRY_COMPARE(host.data->text(),QString("superseded"));
            QTest::qWait(300);
            QCOMPARE(controller.data->text(),QString("superseded"));
            QCOMPARE(connections, 8);
        }

        const auto previous = controller.live;
        server.clearGrants();
        QTRY_VERIFY(previous.expired() && !controller.live.expired() && !host.live.expired());
        host.data = std::make_unique<QMimeData>();
        host.data->setText("after reconnect");
        host.changed();
        QTRY_COMPARE(controller.data->text(),QString("after reconnect"));
        session.setPreferences(false,false);
        QTRY_VERIFY(host.live.expired());
        QVERIFY(host.paste().isEmpty());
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
        // No endpoint on this test adapter. Never fall back to clipboard.get.
        QTRY_COMPARE(session.clipboardMessage(),QStringLiteral("被控端不支持剪贴板同步"));
        QVERIFY(localText.isEmpty());
        QCOMPARE(reads, 0);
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
        session.clipboard().syncNow();
        QCOMPARE(hostText, QString("initial remote"));
        QCOMPARE(writes, 0);
        QCOMPARE(reads, 0);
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
        QTRY_VERIFY(!session.clipboardMessage().isEmpty() &&
                    session.clipboardMessage() != QStringLiteral("被控端不支持剪贴板同步"));
        QTRY_COMPARE(session.clipboardMessage(),QStringLiteral("被控端不支持剪贴板同步"));
        QCOMPARE(reads, 0);
        QVERIFY(!displayed.contains(QStringLiteral("已自动解锁远端桌面")));
        QVERIFY(!displayed.contains(QStringLiteral("远端桌面已解锁")));
        QCOMPARE(lockQueries, expectedQueries);
        QCOMPARE(handoffs, 1);
        QCOMPARE(wakes, curtain ? 1 : 0);
        QCOMPARE(QFileInfo::exists(wakeReceipt), curtain);
        QCOMPARE(writes, 0);
        playback.requestStop();
        QTRY_COMPARE(playback.phase(), SessionSupervisor::Phase::Idle);
        QVERIFY(!playback.sendUnlockInput(password));
    }
};
QTEST_MAIN(CompanionEndToEndTest)
#include "CompanionEndToEndTest.moc"
