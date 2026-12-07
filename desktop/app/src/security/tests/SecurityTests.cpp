// SPDX-License-Identifier: GPL-3.0-only
#include "AutoUnlockController.h"
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace Aurora;
class SecurityTests : public QObject {
    Q_OBJECT
    const DeviceSecretKey key{"tailnet",42,"host"};
private slots:
#ifdef Q_OS_WIN
    void dpapi() {
        QTemporaryDir dir;
        auto store = createNativeSecretStore(dir.path());
        const QByteArray password("DPAPI fixture text for this unit test");
        QVERIFY(!store->hasPassword(key));
        QVERIFY(store->savePassword(key, password));
        QVERIFY(store->hasPassword(key));
        auto reopened = createNativeSecretStore(dir.path());
        auto loaded = reopened->loadPassword(key);
        QVERIFY(loaded && *loaded == password);
        wipeBytes(*loaded);
        const QDir secrets(dir.filePath("secrets"));
        const auto files = secrets.entryList(QDir::Files);
        QCOMPARE(files.size(), 1);
        QFile blob(secrets.filePath(files.first()));
        QVERIFY(blob.open(QIODevice::ReadOnly));
        const auto cipher = blob.readAll();
        QVERIFY(!cipher.isEmpty() && !cipher.contains(password));
        blob.close();
        DeviceSecretKey second{key.tailnetId,key.ownerId,"other-host"};
        DeviceSecretKey other{key.tailnetId,43,key.hostId};
        DeviceSecretKey different{"another-tailnet",42,key.hostId};
        QVERIFY(!store->loadPassword(second));
        QVERIFY(store->savePassword(second, "another"));
        for (const auto &name : secrets.entryList(QDir::Files)) {
            if (name == files.first()) continue;
            QFile swapped(secrets.filePath(name));
            QVERIFY(swapped.open(QIODevice::WriteOnly)); QCOMPARE(swapped.write(cipher), qint64(cipher.size()));
        }
        QVERIFY(!store->loadPassword(second)); // Ciphertext cannot be transplanted between hosts.
        QVERIFY(store->clearPassword(second));
        QVERIFY(!store->hasPassword(second));
        QVERIFY(store->savePassword(second, "second"));
        QVERIFY(store->savePassword(other, "other"));
        QVERIFY(store->savePassword(different, "different"));
        QVERIFY(store->clearAllForAccount(key.tailnetId,key.ownerId));
        QVERIFY(!store->hasPassword(key) && !store->hasPassword(second));
        QVERIFY(store->hasPassword(other) && store->hasPassword(different));
        QVERIFY(!store->savePassword({}, password));
        QVERIFY(!store->clearAllForAccount({},0));
    }
#endif
    void initialCheck_data() {
        QTest::addColumn<bool>("enabled");
        QTest::addColumn<bool>("saved");
        QTest::addColumn<bool>("locked");
        QTest::addColumn<bool>("supported");
        QTest::addColumn<QString>("error");
        QTest::newRow("disabled") << false << true << true << true << QString{};
        QTest::newRow("no-password") << true << false << true << true << QString{};
        QTest::newRow("unlocked") << true << true << false << true << QString{};
        QTest::newRow("unsupported") << true << true << true << false << QString{};
        QTest::newRow("query-error") << true << true << true << true << QStringLiteral("disconnected");
    }
    void initialCheck() {
        QFETCH(bool, enabled); QFETCH(bool, saved); QFETCH(bool, locked); QFETCH(bool, supported); QFETCH(QString, error);
        auto store = createMemorySecretStore();
        if (saved) QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply){ ++queries; reply(locked,supported,error); },
                                        [&](const QByteArray &){ ++sends; return true; }, 0);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        controller.playbackReady(key,enabled);
        controller.playbackReady(key,enabled);
        QCOMPARE(queries, int(enabled && saved));
        QCOMPARE(sends, 0);
        QCOMPARE(messages.count(), int(!supported || !error.isEmpty()));
    }
    void verifyOnce_data() {
        QTest::addColumn<bool>("stillLocked");
        QTest::newRow("success") << false;
        QTest::newRow("failure") << true;
    }
    void verifyOnce() {
        QFETCH(bool, stillLocked);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key,"sample"));
        int queries = 0, sends = 0;
        bool secretMatched = true;
        AutoUnlockController controller(*store, [&](auto reply){ reply(++queries % 2 || stillLocked, true, {}); },
            [&](const QByteArray &bytes){ secretMatched &= bytes == "sample"; ++sends; return true; }, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        for (int session = 1; session <= 2; ++session) {
            controller.resetSession();
            controller.playbackReady(key,true);
            controller.playbackReady(key,true);
            QTRY_COMPARE(messages.count(),session);
            QCOMPARE(messages.last().first().toString(), stillLocked ? QStringLiteral("自动解锁未成功，请手动输入密码") :
                                                                       QStringLiteral("已自动解锁远端桌面"));
            controller.playbackReady(key,true);
            QCOMPARE(sends,session);
            QCOMPARE(queries,2*session);
        }
        QVERIFY(secretMatched);
    }
    void staleAndDuplicateReplies() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key,"sample"));
        AutoUnlockController::LockReply complete;
        int sends = 0;
        AutoUnlockController controller(*store, [&](auto reply){complete = reply;},
                                        [&](const QByteArray &){ ++sends; return true; }, 0);
        controller.playbackReady(key,true);
        controller.resetSession();
        complete(true,true,{});
        QCOMPARE(sends,0);
        controller.playbackReady(key,true);
        complete(true,true,{});
        complete(true,true,{});
        QCOMPARE(sends,1);
        controller.resetSession();
        QCoreApplication::processEvents();
        complete(true,true,{});
        QCOMPARE(sends,1);
    }
};
QTEST_GUILESS_MAIN(SecurityTests)
#include "SecurityTests.moc"
