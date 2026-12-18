// SPDX-License-Identifier: GPL-3.0-only
#include "ClipboardSyncEngine.h"

#include <QSignalSpy>
#include <QtTest>
#include <utility>

using namespace Aurora::Session;

namespace {
struct Fixture
{
    QString local = QStringLiteral("existing clipboard");
    QStringList pushed;
    int pulls = 0;
    int localWrites = 0;
    bool concealed = false;
    QString writeError;
    RemoteClipboardTransport::ReadDone readDone;
    RemoteClipboardTransport::WriteDone writeDone;
    ClipboardSyncEngine engine{
        {[this](QString &text, bool &hidden) {
            text = local;
            hidden = concealed;
            return QString{};
        }, [this](const QString &text) {
            ++localWrites;
            if (writeError.isEmpty()) {
                local = text;
                engine.notifyLocalClipboardChanged();
            }
            return writeError;
        }},
        {[this](RemoteClipboardTransport::ReadDone done) {
            QVERIFY(!readDone);
            ++pulls;
            readDone = std::move(done);
        }, [this](const QString &text, RemoteClipboardTransport::WriteDone done) {
            QVERIFY(!writeDone);
            pushed.append(text);
            writeDone = std::move(done);
        }}
    };

    void read(const QString &text = {}, const QString &error = {})
    {
        QVERIFY(readDone);
        std::exchange(readDone, {})(error, text);
    }

    void written(const QString &error = {})
    {
        QVERIFY(writeDone);
        std::exchange(writeDone, {})(error);
    }
};
}

class ClipboardSyncTests : public QObject
{
    Q_OBJECT
private slots:
    void localChangeAndEcho()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        QCOMPARE(f.local, QStringLiteral("existing clipboard"));
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed, QStringList{f.local});
        f.written();
        f.engine.syncNow();
        f.read(f.local);
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.localWrites, 0);
        QCOMPARE(f.pushed.size(), 1);
    }

    void remoteChangeAndEcho()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read("from host");
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.local, QStringLiteral("from host"));
        QCOMPARE(f.localWrites, 1);
        QVERIFY(f.pushed.isEmpty());
    }

    void concealedAndSizeLimit()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        f.concealed = true;
        f.engine.notifyLocalClipboardChanged();
        QVERIFY(f.engine.statusMessage().isEmpty());
        QVERIFY(f.pushed.isEmpty());
        f.concealed = false;
        f.local = QString(128 * 1024, QChar(0xe9));
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed, QStringList{f.local});
        f.written();
        f.local += 'x';
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed.size(), 1);
        QCOMPARE(f.engine.statusMessage(), QStringLiteral("剪贴板文本超过 256 KB，已跳过同步"));
        QVERIFY(f.engine.available());
        f.engine.syncNow();
        f.read(f.local);
        QCOMPARE(f.localWrites, 0);
        f.local.chop(1);
        f.engine.notifyLocalClipboardChanged();
        QVERIFY(f.engine.statusMessage().isEmpty());
        QCOMPARE(f.pushed.size(), 1);
    }

    void changesDuringRequests()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.engine.syncNow();
        QCOMPARE(f.pulls, 1);
        f.engine.notifyLocalClipboardChanged();
        f.local = "newest";
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed.size(), 1);
        f.written();
        QCOMPARE(f.pushed.last(), f.local);
        f.written();
        f.read("stale remote");
        QCOMPARE(f.localWrites, 0);
        QCOMPARE(f.local, QStringLiteral("newest"));
    }

    void toggleAndLateCallbacks()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.engine.setEnabled(false);
        f.engine.notifyLocalClipboardChanged();
        f.engine.syncNow();
        f.read("from old session");
        QTest::qWait(1300);
        QCOMPARE(f.localWrites, 0);
        QCOMPARE(f.pulls, 1);
        QVERIFY(f.pushed.isEmpty());
        f.engine.setEnabled(true);
        QCOMPARE(f.pulls, 2);
        f.engine.setEnabled(false);
        f.engine.setEnabled(true);
        QCOMPARE(f.pulls, 2);
        f.read("stale");
        QCOMPARE(f.pulls, 3);
        f.read("new session");
        QCOMPARE(f.localWrites, 1);
        QTRY_COMPARE_WITH_TIMEOUT(f.pulls, 4, 2000);
        f.read();
        f.engine.notifyLocalClipboardChanged();
        QVERIFY(f.pushed.isEmpty());
        f.local = "resume";
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed, QStringList{f.local});
    }

    void backoffAndRecovery()
    {
        Fixture f;
        QSignalSpy status(&f.engine, &ClipboardSyncEngine::statusMessageChanged);
        QSignalSpy available(&f.engine, &ClipboardSyncEngine::availableChanged);
        f.engine.setEnabled(true);
        f.read();
        f.engine.syncNow();
        f.read({}, "offline");
        QVERIFY(!f.engine.available());
        QCOMPARE(f.engine.statusMessage(), QStringLiteral("offline"));
        f.engine.syncNow();
        QTest::qWait(1300);
        QCOMPARE(f.pulls, 2);
        QTRY_COMPARE_WITH_TIMEOUT(f.pulls, 3, 1700);
        f.read({}, "offline");
        QTest::qWait(2400);
        QCOMPARE(f.pulls, 3);
        QTRY_COMPARE_WITH_TIMEOUT(f.pulls, 4, 2500);
        f.read("recovered");
        QVERIFY(f.engine.available());
        QVERIFY(f.engine.statusMessage().isEmpty());
        QCOMPARE(status.count(), 2);
        QCOMPARE(available.count(), 3);
    }

    void failedWriteRetriesCurrentClipboard()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        f.engine.notifyLocalClipboardChanged();
        f.written("offline");
        QVERIFY(!f.engine.available());
        f.local = "new copy";
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed.size(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(f.pushed.size(), 2, 3500);
        QCOMPARE(f.pushed.last(), f.local);
        f.written();
        QVERIFY(f.engine.available());
        QVERIFY(f.engine.statusMessage().isEmpty());
    }

    void retryDoesNotPushConcealedReplacement()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        f.engine.notifyLocalClipboardChanged();
        f.written("offline");
        f.local = "private replacement";
        f.concealed = true;
        QTRY_COMPARE_WITH_TIMEOUT(f.pulls, 2, 4200);
        QCOMPARE(f.pushed.size(), 1);
        f.read();
        QVERIFY(f.engine.available());
    }

    void lateWriteCannotRestoreOldDigest()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        f.engine.notifyLocalClipboardChanged();
        f.engine.setEnabled(false);
        f.engine.setEnabled(true);
        f.written();
        f.read();
        f.engine.notifyLocalClipboardChanged();
        QCOMPARE(f.pushed.size(), 2);
        f.written();
    }

    void failedLocalWriteCanBeRetried()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.writeError = "clipboard busy";
        f.read("new");
        QCOMPARE(f.engine.statusMessage(), f.writeError);
        f.writeError.clear();
        f.engine.syncNow();
        f.read("new");
        QCOMPARE(f.local, QStringLiteral("new"));
        QVERIFY(f.engine.statusMessage().isEmpty());
        QVERIFY(f.pushed.isEmpty());
    }

    void disablingDiscardsPendingWrite()
    {
        Fixture f;
        f.engine.setEnabled(true);
        f.read();
        f.engine.notifyLocalClipboardChanged();
        f.local = "pending change";
        f.engine.notifyLocalClipboardChanged();
        f.engine.setEnabled(false);
        f.written("stale error");
        QCOMPARE(f.pushed.size(), 1);
        QVERIFY(f.engine.statusMessage().isEmpty());
        QCOMPARE(f.pulls, 1);
        f.engine.setEnabled(true);
        QCOMPARE(f.pulls, 2);
        f.read();
        QCOMPARE(f.pushed.size(), 1);
    }

    void callbacksAfterDestruction()
    {
        RemoteClipboardTransport::ReadDone read;
        RemoteClipboardTransport::WriteDone written;
        {
            Fixture f;
            f.engine.setEnabled(true);
            f.engine.notifyLocalClipboardChanged();
            read = std::move(f.readDone);
            written = std::move(f.writeDone);
        }
        read({}, "stale");
        written({});
    }
};

QTEST_GUILESS_MAIN(ClipboardSyncTests)
#include "ClipboardSyncTests.moc"
