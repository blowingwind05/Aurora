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
        AutoUnlockController controller(*store, [&](auto reply){ ++queries; reply(locked, supported, false, false, error); },
                                        [&](const QByteArray &, UnlockInputMode){ ++sends; return true; }, {}, 0);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        controller.playbackReady(key,enabled);
        controller.playbackReady(key,enabled);
        if (enabled && saved && !error.isEmpty()) {
            QTRY_COMPARE(queries, 3);
            QCOMPARE(sends, 0);
            QCOMPARE(messages.count(), 1);
            return;
        }
        QCOMPARE(queries, int(enabled && saved));
        QCOMPARE(sends, 0);
        QCOMPARE(messages.count(), int(!supported || !error.isEmpty()));
    }
    void boundedVerification_data() {
        QTest::addColumn<bool>("stillLocked");
        QTest::newRow("success") << false;
        QTest::newRow("failure") << true;
    }
    void boundedVerification() {
        QFETCH(bool, stillLocked);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key,"sample"));
        int queries = 0, sends = 0;
        bool secretMatched = true;
        AutoUnlockController controller(*store, [&](auto reply){ reply(++queries % 2 || stillLocked, true, false, false, {}); },
            [&](const QByteArray &bytes, UnlockInputMode){ secretMatched &= bytes == "sample"; ++sends; return true; }, {}, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        for (int session = 1; session <= 2; ++session) {
            controller.resetSession();
            controller.playbackReady(key,true);
            controller.playbackReady(key,true);
            QTRY_COMPARE(messages.count(),session);
            QCOMPARE(messages.last().first().toString(), stillLocked ? QStringLiteral("自动解锁未成功，请手动输入密码") :
                                                                       QStringLiteral("远端桌面已解锁"));
            controller.playbackReady(key,true);
            QCOMPARE(sends,session);
            QCOMPARE(queries, (stillLocked ? 4 : 2) * session);
        }
        QVERIFY(secretMatched);
    }
    void delayedSignIn() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            ++queries;
            reply(queries < 4, true, false, false, queries == 2 ? QStringLiteral("timeout") : QString{});
        }, [&](const QByteArray &, UnlockInputMode) { ++sends; return true; }, {}, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        controller.playbackReady(key, true);
        controller.acknowledgeInput(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("远端桌面已解锁"));
        QCOMPARE(queries, 4);
        QCOMPARE(sends, 1);
    }
    void lateRejection() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) { reply(++queries == 1, true, false, false, {}); },
            [&](const QByteArray &, UnlockInputMode) { ++sends; return true; }, {}, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        controller.playbackReady(key, true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.last().first().toString(), QStringLiteral("远端桌面已解锁"));
        controller.acknowledgeInput(false);
        QCOMPARE(messages.count(), 1);
        QCOMPARE(messages.last().first().toString(), QStringLiteral("远端桌面已解锁"));
        controller.playbackReady(key, true);
        QCOMPARE(sends, 1);
    }
    void noVerificationReply() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, sends = 0;
        AutoUnlockController::LockReply late;
        AutoUnlockController controller(*store, [&](auto reply) {
            if (++queries == 1) reply(true, true, false, false, {});
            else late = reply;
        }, [&](const QByteArray &, UnlockInputMode) { ++sends; return true; }, {}, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);
        controller.playbackReady(key, true);
        QTRY_COMPARE_WITH_TIMEOUT(messages.count(), 1, 3000);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        QVERIFY(late);
        late(false, true, false, false, {});
        controller.playbackReady(key, true);
        QCOMPARE(messages.count(), 1);
        QCOMPARE(sends, 1);
    }
    void staleAndDuplicateReplies() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key,"sample"));
        AutoUnlockController::LockReply complete;
        int sends = 0;
        AutoUnlockController controller(*store, [&](auto reply){complete = reply;},
                                        [&](const QByteArray &, UnlockInputMode){ ++sends; return true; }, {}, 0);
        controller.playbackReady(key,true);
        controller.resetSession();
        complete(true, true, false, false, {});
        QCOMPARE(sends,0);
        controller.playbackReady(key,true);
        complete(true, true, false, false, {});
        complete(true, true, false, false, {});
        QCOMPARE(sends,1);
        controller.resetSession();
        QCoreApplication::processEvents();
        complete(true, true, false, false, {});
        QCOMPARE(sends,1);
    }
    void readinessLostDuringLockQuery() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        AutoUnlockController::LockReply pending;
        int queries = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) { ++queries; pending = reply; },
            [&](const QByteArray &, UnlockInputMode) { ++sends; return true; }, {}, 1);
        controller.playbackReady(key, true, false);
        QCOMPARE(queries, 0);
        controller.playbackReady(key, true, true);
        const auto oldReply = pending;
        controller.playbackReady(key, true, false);
        controller.playbackReady(key, true, true);
        QCOMPARE(queries, 2);
        oldReply(true, true, false, false, {});
        QCOMPARE(sends, 0);
        pending(true, true, false, false, {});
        QCOMPARE(sends, 1);
        controller.playbackReady(key, true, false);
        controller.playbackReady(key, true, true);
        QTRY_COMPARE(queries, 3);
        pending(false, true, false, false, {});
        QCOMPARE(sends, 1);
    }

    void passwordAlreadyFocused() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            const bool locked = ++queries == 1;
            reply(locked, true, locked, locked, {});
        }, [&](const QByteArray &bytes, UnlockInputMode mode) {
            ++sends;
            return bytes == "sample" && mode == UnlockInputMode::Direct;
        }, [&] { ++wakes; return true; }, 1);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QCOMPARE(sends, 1);
        QCOMPARE(wakes, 0);
        QCOMPARE(queries, 1);
        controller.acknowledgeInput(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("远端桌面已解锁"));
        controller.playbackReady(key, true);
        QCOMPARE(sends, 1);
        QCOMPARE(queries, 2);
    }

    void wakeThenPoll_data() {
        QTest::addColumn<bool>("locked");
        QTest::addColumn<bool>("focusSupported");
        QTest::addColumn<bool>("focused");
        QTest::addColumn<QString>("expectedStatus");
        QTest::newRow("focused-on-final-poll") << true << true << true << QStringLiteral("远端桌面已解锁");
        QTest::newRow("never-focused") << true << true << false << QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁");
        QTest::newRow("focus-probe-unavailable") << true << false << false << QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁");
        QTest::newRow("unlocked-during-poll") << false << false << false << QStringLiteral("远端桌面已解锁");
    }

    void wakeThenPoll() {
        QFETCH(bool, locked);
        QFETCH(bool, focusSupported);
        QFETCH(bool, focused);
        QFETCH(QString, expectedStatus);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            if (++queries == 1) reply(true, true, true, false, {});
            else if (queries == 2) reply(false, false, false, false, {});
            else if (queries == 3) reply(locked, true, focusSupported, focused, {});
            else reply(false, true, false, false, {});
        }, [&](const QByteArray &bytes, UnlockInputMode mode) {
            ++sends;
            return bytes == "sample" && mode == UnlockInputMode::Direct;
        }, [&] { ++wakes; return true; }, 1, 1, 2);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        controller.playbackReady(key, true);
        QCOMPARE(wakes, 1);
        QCOMPARE(queries, 1);
        QCOMPARE(sends, 0);
        controller.acknowledgeWake(true);
        controller.acknowledgeWake(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), expectedStatus);
        controller.playbackReady(key, true);
        QCOMPARE(wakes, 1);
        QCOMPARE(sends, int(focused));
        QCOMPARE(queries, focused ? 4 : 3);
    }

    void wakeRejected_data() {
        QTest::addColumn<bool>("synchronous");
        QTest::newRow("write-failed") << true;
        QTest::newRow("playback-rejected") << false;
    }

    void wakeRejected() {
        QFETCH(bool, synchronous);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            reply(true, true, true, ++queries > 1, {});
        }, [&](const QByteArray &, UnlockInputMode) { ++sends; return true; },
           [&] { ++wakes; return !synchronous; }, 1, 0);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        if (!synchronous) {
            QCoreApplication::processEvents();
            QCOMPARE(messages.count(), 0);
            QCOMPARE(queries, 1);
            controller.acknowledgeWake(false);
        }
        QCOMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("播放进程拒绝了自动解锁请求，密码未发送"));
        controller.acknowledgeWake(true);
        controller.playbackReady(key, true);
        QCoreApplication::processEvents();
        QCOMPARE(wakes, 1);
        QCOMPARE(queries, 1);
        QCOMPARE(sends, 0);
    }

    void wakeMissingAcknowledgment() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            reply(true, true, true, ++queries > 1, {});
        }, [&](const QByteArray &, UnlockInputMode) { ++sends; return true; },
           [&] { ++wakes; return true; }, 1, 0);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QTRY_COMPARE_WITH_TIMEOUT(messages.count(), 1, 3000);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("自动解锁未成功，请手动输入密码"));
        controller.acknowledgeWake(true);
        QCoreApplication::processEvents();
        QCOMPARE(wakes, 1);
        QCOMPARE(queries, 1);
        QCOMPARE(sends, 0);
    }

    void focusReplyAfterPlaybackStops() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, sends = 0;
        AutoUnlockController::LockReply pending;
        AutoUnlockController controller(*store, [&](auto reply) {
            if (++queries == 1) reply(true, true, true, false, {});
            else pending = reply;
        }, [&](const QByteArray &, UnlockInputMode) { ++sends; return true; }, [] { return true; }, 1, 0);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        controller.acknowledgeWake(true);
        QTRY_COMPARE(queries, 2);
        QVERIFY(pending);
        controller.playbackReady(key, true, false);
        pending(true, true, true, true, {});
        controller.playbackReady(key, true);
        QCOMPARE(queries, 2);
        QCOMPARE(sends, 0);
        QCOMPARE(messages.count(), 0);
    }

    void focusUnavailable_data() {
        QTest::addColumn<bool>("windows");
        QTest::addColumn<bool>("duringPoll");
        QTest::newRow("windows") << true << false;
        QTest::newRow("generic") << false << false;
        QTest::newRow("windows-during-poll") << true << true;
        QTest::newRow("generic-during-poll") << false << true;
    }

    void focusUnavailable() {
        QFETCH(bool, windows);
        QFETCH(bool, duringPoll);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        const auto expectedMode = windows ? UnlockInputMode::WindowsFallback : UnlockInputMode::Generic;
        AutoUnlockController controller(*store, [&](auto reply) {
            ++queries;
            reply(queries <= (duringPoll ? 2 : 1), true, duringPoll && queries == 1, false, {});
        }, [&](const QByteArray &bytes, UnlockInputMode mode) {
            ++sends;
            return bytes == "sample" && mode == expectedMode;
        }, [&] { ++wakes; return true; }, 1, 0);
        controller.setRemoteIsWindows(windows);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QCOMPARE(sends, int(!duringPoll));
        QCOMPARE(wakes, int(duringPoll));
        if (duringPoll) controller.acknowledgeWake(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("远端桌面已解锁"));
        controller.playbackReady(key, true);
        QCOMPARE(sends, int(!duringPoll));
        QCOMPARE(queries, duringPoll ? 3 : 2);
    }

    void windows11CurtainWakeTransitionsToWinlogon() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            ++queries;
            if (queries <= 2) reply(true, false, false, false, {}, true);        // Stage 1: locked on Default desktop
            else if (queries == 3) reply(false, false, false, false, {}, false); // Brief desktop switch transition
            else if (queries == 4) reply(true, true, true, false, {}, true);     // Stage 2: Winlogon, focus pending
            else if (queries == 5) reply(true, true, true, true, {}, true);      // Stage 2: Winlogon, password focused
            else reply(false, true, false, false, {}, true);                     // Unlocked
        }, [&](const QByteArray &bytes, UnlockInputMode mode) {
            ++sends;
            return bytes == "sample" && mode == UnlockInputMode::Direct;
        }, [&] { ++wakes; return true; }, 1, 1, 6);
        controller.setRemoteIsWindows(true);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QCOMPARE(wakes, 1);
        QCOMPARE(sends, 0);
        QCOMPARE(queries, 1);
        controller.acknowledgeWake(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("远端桌面已解锁"));
        QCOMPARE(wakes, 1);
        QCOMPARE(sends, 1);
        QCOMPARE(queries, 6);
    }

    void windows11CurtainNeverReachesWinlogon() {
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            ++queries;
            reply(true, false, false, false, {}, true); // Stuck in Stage 1 (Default desktop locked)
        }, [&](const QByteArray &, UnlockInputMode) {
            ++sends;
            return true;
        }, [&] { ++wakes; return true; }, 1, 1, 3);
        controller.setRemoteIsWindows(true);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QCOMPARE(wakes, 1);
        QCOMPARE(sends, 0);
        controller.acknowledgeWake(true);
        QTRY_COMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("未检测到锁屏密码框聚焦，请手动解锁"));
        QCOMPARE(wakes, 1);
        QCOMPARE(sends, 0);
        QCOMPARE(queries, 4);
    }

    void unsupportedNonCurtainStatesNeverWake_data() {
        QTest::addColumn<bool>("locked");
        QTest::addColumn<bool>("sessionStateKnown");
        QTest::newRow("unknown-session") << false << false;
        QTest::newRow("winlogon-uac-unlocked") << false << true;
        QTest::newRow("legacy-unsupported-locked") << true << false;
    }

    void unsupportedNonCurtainStatesNeverWake() {
        QFETCH(bool, locked);
        QFETCH(bool, sessionStateKnown);
        auto store = createMemorySecretStore();
        QVERIFY(store->savePassword(key, "sample"));
        int queries = 0, wakes = 0, sends = 0;
        AutoUnlockController controller(*store, [&](auto reply) {
            ++queries;
            reply(locked, false, false, false, {}, sessionStateKnown);
        }, [&](const QByteArray &, UnlockInputMode) {
            ++sends;
            return true;
        }, [&] { ++wakes; return true; }, 1, 1, 3);
        controller.setRemoteIsWindows(true);
        QSignalSpy messages(&controller, &AutoUnlockController::status);

        controller.playbackReady(key, true);
        QCOMPARE(messages.count(), 1);
        QCOMPARE(messages.first().first().toString(), QStringLiteral("无法确认远端锁屏状态，请手动解锁"));
        QCOMPARE(wakes, 0);
        QCOMPARE(sends, 0);
        QCOMPARE(queries, 1);
    }
};
QTEST_GUILESS_MAIN(SecurityTests)
#include "SecurityTests.moc"
