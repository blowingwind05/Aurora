// SPDX-License-Identifier: GPL-3.0-only
#include "AuroraMore.h"
#include "../desktop/HomePreview.h"
#include "../desktop/DesktopLog.h"
#include "../discovery/serverinfo/ServerInfoClient.h"
#include "../presence/UdpPresenceTransport.h"
#include "../session/control/ControlDiagnostic.h"
#ifdef MORE_STREAM_CONTROL
#include "ControlAdapter.h"
#endif

#include <QGuiApplication>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QSslSocket>
#include <QTest>

#include <cstring>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {

constexpr int responseLimit = 1024 * 1024;
const auto networkError = QStringLiteral("无法连接更新服务器，请检查网络后重试。");
const auto noStable = QStringLiteral("更新服务器未返回可用的正式版本。");
const auto latest = QStringLiteral("当前已是最新版本");

QByteArray release(const QByteArray &tag)
{
    return "{\"draft\":false,\"prerelease\":false,\"tag_name\":\"" + tag + "\"}";
}

class MemoryReply final : public QNetworkReply
{
public:
    explicit MemoryReply(const QNetworkRequest &request, QObject *parent) : QNetworkReply(parent)
    {
        setRequest(request);
        setUrl(request.url());
        setOperation(QNetworkAccessManager::GetOperation);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        open(ReadOnly | Unbuffered);
    }

    bool isSequential() const override { return true; }

    qint64 bytesAvailable() const override
    {
        return data.size() + QNetworkReply::bytesAvailable();
    }

    void push(const QByteArray &bytes)
    {
        data.append(bytes);
        emit readyRead();
    }

    void redirect(const QUrl &to)
    {
        setAttribute(QNetworkRequest::RedirectionTargetAttribute, to);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 302);
        push("redirect body");
        complete(302);
    }

    void response(int status, const QByteArray &range)
    {
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (!range.isEmpty()) setRawHeader("Content-Range", range);
    }

    void announceLength(qint64 bytes)
    {
        setHeader(QNetworkRequest::ContentLengthHeader, bytes);
        emit metaDataChanged();
    }

    void complete(int status, NetworkError error = NoError)
    {
        if (status)
            setAttribute(QNetworkRequest::HttpStatusCodeAttribute, status);
        if (error != NoError)
            setError(error, QStringLiteral("offline fixture"));
        setFinished(true);
        emit finished();
    }

    void abort() override
    {
        aborted = true;
        complete(0, OperationCanceledError);
    }

    bool aborted = false;

protected:
    qint64 readData(char *buffer, qint64 maxLength) override
    {
        const qint64 count = qMin(maxLength, qint64(data.size()));
        if (!count)
            return isFinished() ? -1 : 0;
        std::memcpy(buffer, data.constData(), count);
        data.remove(0, count);
        return count;
    }

private:
    QByteArray data;
};

class OfflineNetwork final : public QNetworkAccessManager
{
public:
    int requests = 0;
    MemoryReply *reply = nullptr;
    MemoryReply *mirror = nullptr;

protected:
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request, QIODevice *) override
    {
        Q_ASSERT(operation == GetOperation);
        Q_UNUSED(operation);
        ++requests;
        auto *result = new MemoryReply(request, this);
        if (request.url().host().endsWith("cnb.cool")) mirror = result;
        else reply = result;
        return result;
    }
};

QList<QUrl> openedUrls;
bool openSucceeded = true;

bool fakeOpen(const QUrl &url)
{
    openedUrls.append(url);
    return openSucceeded;
}

class OfflineBridge final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state CONSTANT)

public:
    QVariantMap state() const
    {
        return {{"deviceAccess", "signedOut"}, {"reduceMotion", true}, {"applicationVersion", "0.8.0.0"}};
    }

    Q_INVOKABLE void send(const QString &action, const QString &, int)
    {
        requests.append(action);
    }

    QStringList requests;
};

class MoreTests final : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        openedUrls.clear();
        openSucceeded = true;
    }

    void homePreview()
    {
        using namespace aurora::tailscale;
        QTemporaryDir root;
        QVERIFY(root.isValid());
        HomePreview preview;
        preview.load(root.path(), true);
        Status status;
        status.state = BackendState::Connected;
        status.account = AccountIdentity{23, "node", "network"};
        status.displayName = "Alice";
        status.loginName = "alice@github";
        const QString photo = "data:image/png;base64,AQID";
        QVERIFY(QDir(root.path()).mkdir("Wallpapers"));
        QFile cover(root.filePath("Wallpapers/" + QString(64, 'A') + ".jpg"));
        QVERIFY(cover.open(QIODevice::WriteOnly));
        cover.close();
        QVariantMap live{{"devices", QVariantList{QVariantMap{{"displayName", "Studio"},
            {"deviceId", "private-host"}, {"online", true}, {"lanAddress", "192.0.2.1"},
            {"wallpaperUrl", QUrl::fromLocalFile(cover.fileName()).toString()}, {"canConnect", true}}}}};
        preview.project(status, true, false, live);
        preview.updateAvatar(photo, live);
        QFile file(root.filePath("home-preview-v1.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto data = file.readAll();
        file.close();
        QVERIFY(!data.contains("private-host") && !data.contains("192.0.2.1") && !data.contains("online"));

        HomePreview cold;
        cold.load(root.path(), true);
        QVariantMap view;
        cold.project({}, true, true, view);
        QCOMPARE(view.value("accountName").toString(), QStringLiteral("Alice"));
        QCOMPARE(view.value("accountAvatar").toString(), photo);
        QCOMPARE(view.value("deviceAccess").toString(), QStringLiteral("preview"));
        const auto card = view.value("devices").toList().value(0).toMap();
        QCOMPARE(card.value("displayName").toString(), QStringLiteral("Studio"));
        QCOMPARE(card.value("online").toBool(), false);
        QVERIFY(!card.value("canConnect").toBool());
        QCOMPARE(QUrl(card.value("wallpaperUrl").toString()).toLocalFile(), cover.fileName());
        view.clear();
        cold.project(status, true, true, view);
        QCOMPARE(view.value("devices").toList().size(), 1);
        HomePreview other;
        other.load(root.path(), false);
        view.clear();
        other.project({}, false, true, view);
        QVERIFY(view.isEmpty());
        status.account->ownerId++;
        status.displayName = "Bob";
        cold.project(status, true, true, view);
        QVERIFY(view.value("devices").toList().isEmpty());
        QVERIFY(view.value("accountAvatar").toString().isEmpty());
        status.state = BackendState::NeedsLogin;
        cold.project(status, true, false, view);
        QVERIFY(!file.exists());
    }

    void exportLogs()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.0+build-private");
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        QSignalSpy notices(&more, &AuroraMore::notice);
        QString suggested, destination;
        int calls = 0;
        more.setLogExport(log, [&](const QString &name) {
            ++calls;
            suggested = name;
            return destination;
        });
        more.request("exportLogs?path=ignored");
        QCOMPARE(calls, 0);
        more.request("exportLogs");
        QCOMPARE(calls, 1);
        QVERIFY(notices.isEmpty());
        QVERIFY(QRegularExpression("^Aurora-[0-9]{8}-[0-9]{6}\\.txt$").match(suggested).hasMatch());
        QCOMPARE(DesktopLog::suggestedName(QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5))),
                 QStringLiteral("Aurora-20260102-030405.txt"));

        destination = data.filePath("missing/" + suggested);
        more.request("exportLogs");
        QCOMPARE(notices.count(), 1);
        QVERIFY(notices.takeFirst().first().toString().contains(QStringLiteral("失败")));
        QVERIFY(!QFileInfo::exists(destination));

        destination = data.filePath(suggested);
        more.request("exportLogs");
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.takeFirst().first().toString(), QStringLiteral("日志已导出"));
        QCOMPARE(network.requests, 0);
        QVERIFY(openedUrls.isEmpty());
        QFile file(destination);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto lines = QString::fromUtf8(file.readAll()).split('\n');
        QVERIFY(lines.size() >= 8);
        QVERIFY(lines[0].startsWith(QStringLiteral("导出时间：")));
        QVERIFY(QDateTime::fromString(lines[0].section(QChar(0xff1a), 1), Qt::ISODateWithMs).isValid());
        QCOMPARE(lines[1], QStringLiteral("Aurora 版本：0.8.0"));
        QVERIFY(lines[2].startsWith(QStringLiteral("设备型号：")) && lines[2].size() > 5);
        QVERIFY(lines[3].startsWith(QStringLiteral("系统版本：") + QSysInfo::prettyProductName()));
#ifdef Q_OS_WIN
        QVERIFY(lines[3].contains(QSysInfo::kernelVersion()));
#endif
        QCOMPARE(lines[4], QStringLiteral("架构：") + QSysInfo::currentCpuArchitecture());
        QVERIFY(lines[5].isEmpty());
        QVERIFY(QDateTime::fromString(lines[6].section(' ', 0, 0), Qt::ISODateWithMs).isValid());
        QVERIFY(lines[6].endsWith(" app.start version=0.8.0"));
        QVERIFY(!lines.join('\n').contains("build-private"));
    }

    void structuredEvents()
    {
        using namespace aurora::tailscale;
        using Aurora::Presence::ScanStatus;
        using Lifecycle = Aurora::Host::LifecycleController;
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.0");
        Status status;
        status.state = BackendState::Connected;
        status.account = AccountIdentity{123456789, "private-node", "private-network"};
        status.loginUrl = QUrl("https://example.invalid/login?secret=private-token");
        status.loginName = "private-user@example.invalid";
        status.displayName = "private-owner";
        status.peers.append(Peer{"private-peer", "private-machine", "Windows", QHostAddress("100.81.1.2"), {}, true});
        log.account(true, {StatusError::None, status});
        log.account(true, {StatusError::None, status});
        log.account(true, {StatusError::Timeout, {}});
        log.account(false, {StatusError::None, status});
        log.account(true, {StatusError::None, status});
        log.profiles(StatusError::Transport, 0);
        log.profiles(StatusError::None, 2);
        log.devices(true, ScanStatus::SocketError, 0);
        log.devices(false, ScanStatus::Complete, 0);
        log.devices(true, ScanStatus::Complete, 1);
        log.embeddedDevices(StatusError::Timeout, 2, 0);
        log.embeddedDevices(StatusError::None, 0, 3);
        log.routes(Aurora::Discovery::ServerInfo::Status::Timeout, 0);
        log.routes(Aurora::Discovery::ServerInfo::Status::Complete, 1);
        log.refresh(true, "Timeout");
        log.refresh(true, nullptr);
        Lifecycle::State state;
        state.phase = Lifecycle::Phase::Failed;
        state.error = QStringLiteral("内置 Sunshine 已退出。日志位于 C:/Users/private-owner/log.txt\nprivate-password");
        state.settingsSession = "private-session";
        log.host(state, true);
        log.host(state, true);
        state.error = QStringLiteral("无法启动 Aurora 锁屏服务（Windows 错误 1067）。");
        log.host(state, true);
        state.phase = Lifecycle::Phase::Ready;
        state.error.clear();
        log.host(state, true);
        log.stream("Connecting", "entered");
        log.exchange(2, 1, "HostRoutes", false, "OfferTimeout", 6, 20, 2200, -1, 2220, 2220, 500);
        log.exchange(2, 2, "HostRoutes", false, "HostIdentityVerified", 12, 25, 80, -1, 105, 2825, 0);
        log.performance({{"latency", "12 ms"}, {"bitrate", "private-token"}}, false);
        log.performance({{"latency", "16 ms"}}, true);
        log.performance({{"latency", "18 ms"}}, false);
        log.control({"PrivacyStatus", "TimedOut", "empty", 4, true});
        log.sessionEnd("RelayLost", 76, false, 0, StatusError::Transport);
        qWarning("private-clipboard --private-argument 100.81.1.2");
        QFile unrelated(data.filePath("Logs/worker.log"));
        QVERIFY(unrelated.open(QIODevice::WriteOnly));
        unrelated.write("private-stderr");
        unrelated.close();
        QFile output(data.filePath("output.txt"));
        QVERIFY(log.save(output.fileName()));
        QVERIFY(output.open(QIODevice::ReadOnly));
        const auto text = output.readAll();
        QCOMPARE(text.count("account.poll.embedded result=ok state=Connected peers=1"), 1);
        QVERIFY(text.contains("account.poll.embedded result=summary state=Connected peers=1 repeats=1"));
        QVERIFY(text.contains("outageMs="));
        QVERIFY(text.contains("account.poll.embedded result=failed state=Unknown peers=0 reason=Timeout code=5"));
        QVERIFY(text.contains("account.poll.system result=ok"));
        QVERIFY(text.contains("channelMs=20 offerMs=2200 retryInMs=500"));
        QVERIFY(text.contains("channelMs=25 offerMs=80 recovered=1"));
        QVERIFY(text.contains("stream.metrics result=poor latency=16 ms"));
        QVERIFY(text.contains("stream.metrics result=recovered latency=18 ms"));
        QVERIFY(!text.contains("private-token"));
        QVERIFY(text.contains("account.poll.embedded result=recovered"));
        QVERIFY(text.contains("account.profiles result=recovered count=2"));
        QVERIFY(text.contains("devices.poll.lan result=failed count=0 reason=SocketError"));
        QVERIFY(text.contains("devices.poll.lan result=recovered count=1"));
        QVERIFY(text.contains("devices.poll.system result=ok count=0"));
        QVERIFY(text.contains("devices.poll.embedded result=failed count=0 errors=2 reason=Timeout"));
        QVERIFY(text.contains("devices.poll.embedded result=recovered count=3"));
        QVERIFY(text.contains("devices.routes result=recovered hosts=1"));
        QVERIFY(text.contains("devices.refresh result=failed reason=Timeout"));
        QVERIFY(text.contains("devices.refresh result=recovered"));
        QCOMPARE(text.count("host.state"), 3);
        QVERIFY(text.contains("reason=HostExited"));
        QVERIFY(text.contains("reason=WindowsError code=1067"));
        QVERIFY(text.contains("host.state phase=Ready"));
        QVERIFY(text.contains("stream stage=Connecting"));
        QVERIFY(text.contains("control operation=PrivacyStatus status=TimedOut viaPlayback=1 exitCode=4 detail=empty"));
        QVERIFY(text.contains("stream.end reason=RelayLost forced=0 exitCode=76 relayError=Transport relayCode=4"));
        for (const auto *secret : {"private-", "example.invalid", "100.81.1.2", "123456789", "C:/Users/"})
            QVERIFY(!text.contains(secret));
    }

    void rollingFilesAndAtomicSave()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        QDir logs(data.filePath("Logs"));
        const auto current = logs.filePath("desktop-0.log");
        // Simulate full files at real production sizes without thousands of appends.
        for (int i = 0; i < 4; ++i) {
            DesktopLog log;
            log.start(data.path(), QStringLiteral("0.8.%1").arg(i));
            QFile file(current);
            QVERIFY(file.open(QIODevice::Append));
            const QByteArray padding(int(DesktopLog::fileLimit - file.size() - 1), ' ');
            QCOMPARE(file.write(padding), padding.size());
            QCOMPARE(file.write("\n"), 1);
            file.close();
            QCOMPARE(file.size(), DesktopLog::fileLimit);
        }
        DesktopLog log;
        log.start(data.path(), "0.8.4");
        QCOMPARE(logs.entryList(QDir::Files).size(), 3);
        for (const auto &info : logs.entryInfoList(QDir::Files))
            QVERIFY(info.size() > 0 && info.size() <= 2 * 1024 * 1024);
        QFile output(data.filePath("combined.txt"));
        QVERIFY(log.save(output.fileName()));
        QVERIFY(output.open(QIODevice::ReadOnly));
        const auto text = output.readAll();
        output.close();
        QCOMPARE(text.count("app.start"), 3);
        QVERIFY(!text.contains("version=0.8.0"));
        QVERIFY(!text.contains("version=0.8.1"));
        QVERIFY(text.indexOf("version=0.8.2") < text.indexOf("version=0.8.3"));
        QVERIFY(text.indexOf("version=0.8.3") < text.indexOf("version=0.8.4"));
        QVERIFY(!log.save(current));
        QFile bad(logs.filePath("desktop-1.log"));
        QVERIFY(bad.open(QIODevice::Append));
        QCOMPARE(bad.write("!"), 1);
        bad.close();
        QVERIFY(!log.save(output.fileName()));
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), text);
        DesktopLog disabled;
        disabled.start({}, "0.8.0");
        QVERIFY(!disabled.save(output.fileName()));
    }

#ifdef MORE_STREAM_CONTROL
    void controlResultWithoutPayload()
    {
        using namespace Aurora::Stream::Control;
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.0");
        Adapter adapter;
        connect(&adapter, &Adapter::controlResult, this, [&](const Diagnostic &summary) { log.control(summary); });
        Authorization request;
        request.token = QUuid::createUuid();
        request.operation = Operation::AppearanceSave;
        request.executable = "private-path";
        request.appearanceFile = "private-image";
        request.safetySessionId = "private-token";
        // No authorization callback, so the adapter must reject before launching any process.
        QVERIFY(adapter.start(request));
        QTRY_VERIFY(!adapter.busy());
        QFile output(data.filePath("output.txt"));
        QVERIFY(log.save(output.fileName()));
        QVERIFY(output.open(QIODevice::ReadOnly));
        const auto text = output.readAll();
        QVERIFY(text.contains("control operation=AppearanceSave status=InvalidAuthorization"));
        QVERIFY(!text.contains("private-"));
        QVERIFY(!text.contains(request.token.toString(QUuid::WithoutBraces).toLatin1()));
    }

    void macControlSummary()
    {
        using Aurora::Stream::Control::Adapter;
        const QByteArray prefix("aurora-control/1,summary\t");
        const auto summary = Adapter::playbackDiagnostic(prefix + "0\t1");
        QVERIFY(summary && summary->viaPlayback);
        QCOMPARE(QByteArray(summary->operation), QByteArray("Privacy"));
        QCOMPARE(QByteArray(summary->status), QByteArray("PrivacyReported"));
        QVERIFY(!summary->exitCode && !summary->detail);
        for (const auto *invalid : {"", "5\t1", "1\t-1", "1\t99", "0\t1\tsecret", "0\t1\n",
                                    "00\t1", "0\tx", "1\t1 secret", "private\t1"})
            QVERIFY(!Adapter::playbackDiagnostic(prefix + invalid));
        QVERIFY(!Adapter::playbackDiagnostic("aurora-control/1,result\tprivate-token"));
    }
#endif

    void fixedLinks()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        QSignalSpy notices(&more, &AuroraMore::notice);
        QCOMPARE(more.feedbackAddress(), QStringLiteral("blowingwind05@mail.ustc.edu.cn"));
        for (const auto *action : {"source", "help", "mail", "issues", "author", "license",
                                   "moonlight", "sunshine", "tailscale", "SOURCE", "source?url=a",
                                   "https://example.invalid/", "mailto:user@example.invalid", ""}) {
            more.request(QString::fromLatin1(action));
        }
        const QList<QUrl> expected{
            QUrl("https://github.com/blowingwind05/Aurora"),
            QUrl::fromEncoded("https://github.com/blowingwind05/Aurora"
                "#%E5%BC%80%E5%A7%8B%E4%BD%BF%E7%94%A8"),
            QUrl("mailto:blowingwind05@mail.ustc.edu.cn"),
            QUrl("https://github.com/blowingwind05/Aurora/issues/new/choose"),
            QUrl("https://github.com/blowingwind05"),
            QUrl("https://github.com/blowingwind05/Aurora/blob/main/LICENSE"),
            QUrl("https://github.com/moonlight-stream/moonlight-qt"),
            QUrl("https://github.com/SunshineStream/Sunshine"),
            QUrl("https://github.com/tailscale/tailscale")
        };
        QCOMPARE(openedUrls, expected);
        QVERIFY(notices.isEmpty());
        QCOMPARE(network.requests, 0);
        openSucceeded = false;
        more.request("source");
        more.request("mail");
        QCOMPARE(notices.size(), 2);
        QCOMPARE(notices.at(0).first().toString(), QStringLiteral("无法打开链接。"));
        QCOMPARE(notices.at(1).first().toString(), QStringLiteral("无法打开系统邮件应用。"));
    }

    void nativeUpdateCheckTakesPrecedence()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        more.setNativeUpdateCheck([] { return true; });
        more.request("checkUpdates");
        QCOMPARE(network.requests, 0);
        QVERIFY(!more.checking());

        more.setNativeUpdateCheck([] { return false; });
        more.request("checkUpdates");
        QCOMPARE(network.requests, 2);
        network.reply->complete(404, QNetworkReply::ContentNotFoundError);
        QVERIFY(more.checking());
        network.mirror->complete(404, QNetworkReply::ContentNotFoundError);
        QVERIFY(!more.checking());
    }

    void requestPolicyAndDeduplication()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.request("checkUpdates");
        QCOMPARE(network.requests, 0);
        more.setApplicationVersion("0.8.0.0");
        QCOMPARE(more.versionLabel(), QStringLiteral("版本 0.8.0"));

        QSignalSpy checking(&more, &AuroraMore::checkingChanged);
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.request("checkUpdates");
        more.request("checkUpdates");
        QCOMPARE(network.requests, 2);
        QCOMPARE(checking.size(), 1);
        QVERIFY(more.checking());
        const auto request = network.reply->request();
        QCOMPARE(request.url(), QUrl("https://raw.githubusercontent.com/blowingwind05/Aurora/main/updates/latest.json"));
        QCOMPARE(request.rawHeader("User-Agent"), QByteArray("Aurora/0.8.0.0"));
        QCOMPARE(request.rawHeader("Accept"), QByteArray("application/json"));
        QVERIFY(!request.hasRawHeader("X-GitHub-Api-Version"));
        QCOMPARE(request.rawHeader("Accept-Encoding"), QByteArray("identity"));
        QCOMPARE(request.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(), int(QNetworkRequest::ManualRedirectPolicy));
        QCOMPARE(request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(), int(QNetworkRequest::Manual));
        QCOMPARE(request.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(), int(QNetworkRequest::Manual));

        network.reply->push(release("0.8"));
        network.reply->complete(200);
        QVERIFY(!more.checking());
        QCOMPARE(checking.size(), 2);
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), latest);

        more.request("checkUpdates");
        QCOMPARE(network.requests, 4);
        network.reply->complete(0, QNetworkReply::HostNotFoundError);
        QCOMPARE(notices.size(), 1);
        QCOMPARE(network.mirror->url(), QUrl("https://cnb.cool/Aurora_CNB/Aurora/-/git/raw/main/updates/latest.json"));
        more.request("checkUpdates");
        QCOMPARE(network.requests, 4);
        network.mirror->complete(0, QNetworkReply::HostNotFoundError);
        QVERIFY(!more.checking());
        QCOMPARE(notices.size(), 2);
        QCOMPARE(notices.last().first().toString(), networkError);
    }

    void releaseResults_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<int>("status");
        QTest::addColumn<QString>("expected");
        QTest::newRow("newer") << release(" V0.8.0.1 ") << 200 << QStringLiteral("发现新版本 0.8.0.1。");
        QTest::newRow("normalizes-two-parts") << release("v0.8") << 200 << latest;
        QTest::newRow("unicode-trim") << release("\\u3000V0.8\\u00a0") << 200 << latest;
        QTest::newRow("empty-tag") << release("") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("string-false") << QByteArray(R"({"draft":"false","prerelease":false,"tag_name":"9.9"})") << 200 << noStable;
        QTest::newRow("draft-before-tag") << QByteArray(R"({"draft":true,"prerelease":false,"tag_name":"bad"})") << 200 << noStable;
        QTest::newRow("normalizes-zero-revision") << release("0.8.0.0") << 200 << latest;
        QTest::newRow("numeric-order") << release("0.10") << 200 << QStringLiteral("发现新版本 0.10.0。");
        QTest::newRow("current-ahead") << release("0.7.9.1") << 200 << QStringLiteral("当前版本高于已发布的正式版本 0.7.9.1。");
        QTest::newRow("version-int32-rules") << release("v +0 . 08. -0") << 200 << latest;
        QTest::newRow("int32-overflow") << release("2147483648.0") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("negative") << release("0.-8") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("single-part") << release("8") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("extra-part") << release("0.8.0.0.0") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("suffix") << release("0.8-rc.1") << 200 << QStringLiteral("无法识别正式版本号。");
        QTest::newRow("draft") << QByteArray("{\"draft\":true,\"prerelease\":false,\"tag_name\":\"9.9\"}") << 200 << noStable;
        QTest::newRow("prerelease") << QByteArray("{\"draft\":false,\"prerelease\":true,\"tag_name\":\"9.9\"}") << 200 << noStable;
        QTest::newRow("missing-prerelease") << QByteArray("{\"draft\":false,\"tag_name\":\"9.9\"}") << 200 << noStable;
        QTest::newRow("explicit-bool") << QByteArray("{\"draft\":false,\"prerelease\":0,\"tag_name\":\"9.9\"}") << 200 << noStable;
        QTest::newRow("string-tag") << QByteArray("{\"draft\":false,\"prerelease\":false,\"tag_name\":8}") << 200 << noStable;
        QTest::newRow("primitive-root") << QByteArray("true") << 200 << noStable;
        QTest::newRow("invalid-json") << QByteArray("{") << 200 << QStringLiteral("无法读取版本信息。");
        QTest::newRow("not-found") << QByteArray() << 404 << QStringLiteral("更新服务器未返回可用的正式版本（HTTP 404）。");
        QTest::newRow("denied") << QByteArray() << 403 << QStringLiteral("无法检查更新。更新服务器返回 HTTP 403。");
        QTest::newRow("rate-limited") << QByteArray() << 429 << QStringLiteral("无法检查更新。更新服务器返回 HTTP 429。");
        QTest::newRow("redirect") << release("99.9") << 302 << QStringLiteral("无法检查更新。更新服务器返回 HTTP 302。");
        QTest::newRow("2xx-other") << release("0.8") << 201 << latest;
    }

    void releaseResults()
    {
        QFETCH(QByteArray, body);
        QFETCH(int, status);
        QFETCH(QString, expected);
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0.0");
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.request("checkUpdates");
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        if (!body.isEmpty())
            network.reply->push(body);
        network.reply->complete(status, status == 404 ? QNetworkReply::ContentNotFoundError : QNetworkReply::NoError);
        const bool failure = expected.startsWith("无法") || expected.startsWith("更新服务器");
        QCOMPARE(network.requests, 2);
        if (failure) {
            QVERIFY(notices.isEmpty());
            QCOMPARE(network.mirror->url().host(), QString("cnb.cool"));
            if (!body.isEmpty()) network.mirror->push(body);
            network.mirror->complete(status);
        }
        QVERIFY(!more.checking());
        if (expected.startsWith(QStringLiteral("发现新版本"))) {
            QCOMPARE(details.count(), 1);
            QCOMPARE(QStringLiteral("发现新版本 %1。").arg(more.updateVersion()), expected);
            QVERIFY(notices.isEmpty());
        } else {
            QCOMPARE(notices.size(), 1);
            QCOMPARE(notices.first().first().toString(), expected);
        }
    }

    void unknownVersion()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion({});
        QCOMPARE(more.versionLabel(), QStringLiteral("版本未知"));
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.request("checkUpdates");
        QCOMPARE(network.requests, 0);
        QVERIFY(!more.checking());
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), QStringLiteral("无法读取当前版本。"));
    }

    static QByteArray releaseWithFiles(const QByteArray &delta = "delta")
    {
        auto asset = [](const QString &name, const QByteArray &body) {
            return QJsonObject{{"name", name}, {"size", int(body.size())},
                {"digest", "sha256:" + QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex())},
                {"browser_download_url", "https://untrusted.invalid/other.exe"}};
        };
        return QJsonDocument(QJsonObject{{"tag_name","v0.9.0"}, {"prerelease",false}, {"draft",false},
            {"body","版本说明"}, {"assets",QJsonArray{asset("Aurora-0.9.0-Setup.exe",delta.size() > 8 ? delta + "full" : QByteArray("complete")),
                asset("Aurora-0.7.0-to-0.9.0-Patch.exe","wrong"), asset("Aurora-0.8.0-to-0.9.0-Patch.exe",delta)}}}).toJson();
    }

    void downloadAndDefer_data()
    {
        QTest::addColumn<int>("status");
        QTest::newRow("exact-base") << 200;
        QTest::newRow("corrupt-delta") << 0;
        QTest::newRow("unavailable-delta") << 503;
    }

    void downloadAndDefer()
    {
        QFETCH(int, status);
        OfflineNetwork network;
        bool busy = true;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0.0");
        more.watchSessions([&] { return busy; });
        QByteArray received;
        int calls = 0;
        more.setInstaller([&](const QString &path, const QByteArray &, const QByteArray &) {
            QFile payload(path);
            if (payload.open(QIODevice::ReadOnly)) received = payload.readAll();
            ++calls;
            return false; // No installer or desktop is launched by this fixture.
        });
        QSignalSpy notices(&more, &AuroraMore::notice);
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        more.request("checkUpdates");
        network.reply->push(releaseWithFiles());
        network.reply->complete(200);
        QCOMPARE(details.count(), 1);
        QVERIFY(more.canInstallUpdate());
        QCOMPARE(more.updateNotes(), QStringLiteral("版本说明"));
        more.request("openUpdate");
        QCOMPARE(details.count(), 2);
        QCOMPARE(network.requests, 2);
        more.request("installUpdate");
        more.request("installUpdate");
        QCOMPARE(network.requests, 4);
        QCOMPARE(network.reply->url(), QUrl("https://github.com/blowingwind05/Aurora/releases/download/v0.9.0/Aurora-0.8.0-to-0.9.0-Patch.exe"));
        network.reply->push("de");
        QCOMPARE(more.updateProgress(), 0);
        if (status != 503) network.reply->push(status == 0 ? "ad!" : "lta");
        network.reply->complete(status == 0 ? 200 : status);
        if (status == 503) {
            QVERIFY(notices.isEmpty());
            QCOMPARE(network.requests, 4);
            QCOMPARE(network.mirror->url(), QUrl("https://cnb.cool/Aurora_CNB/Aurora/-/releases/download/v0.9.0/Aurora-0.8.0-to-0.9.0-Patch.exe"));
            network.mirror->complete(503);
        }
        if (status != 200) {
            QCOMPARE(notices.size(), 1);
            const int attempts = 4;
            QCOMPARE(network.requests, attempts);
            QCOMPARE(more.updateProgress(), -1);
            QCOMPARE(calls, 0);
            more.request("installUpdate");
            QCOMPARE(network.requests, attempts + 2);
            QVERIFY(network.reply->url().path().endsWith("-Patch.exe"));
            network.reply->push("delta");
            network.reply->complete(200);
        }
        QCOMPARE(more.updateProgress(), 101);
        QCOMPARE(calls, 0);
        busy = false;
        QTRY_COMPARE(calls, 1);
        QCOMPARE(received, QByteArray("delta"));
        QCOMPARE(more.updateProgress(), -1);
    }

    void raceBothSources()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        more.watchSessions([] { return true; });
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        more.request("checkUpdates");
        QCOMPARE(network.requests, 2);
        network.reply->push("{");
        network.mirror->push(releaseWithFiles());
        network.mirror->complete(200);
        QVERIFY(network.reply->aborted);
        more.request("installUpdate");
        QCOMPARE(network.requests, 4);
        network.mirror->push("d");
        network.reply->push("delta");
        network.reply->complete(200);
        QVERIFY(network.mirror->aborted);
        QCOMPARE(more.updateProgress(), 101);
    }

    void fasterPrefixWinsAndRetriesSamePatch()
    {
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.4");
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setLogExport(log, [](const QString &) { return QString(); });
        more.setApplicationVersion("0.8.0");
        more.watchSessions([] { return true; });
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        const QByteArray patch(128 * 1024, 'p');
        more.request("checkUpdates");
        network.reply->push(releaseWithFiles(patch));
        network.reply->complete(200);
        more.request("installUpdate");
        auto *slow = network.reply;
        slow->push(QByteArray(4096, 'x'));
        network.mirror->push(patch.left(65536));
        QVERIFY(slow->aborted);
        QCOMPARE(more.updateProgress(), 50);
        network.mirror->complete(0, QNetworkReply::RemoteHostClosedError);
        QCOMPARE(network.requests, 5);
        QVERIFY(network.reply->url().path().endsWith("-Patch.exe"));
        QCOMPARE(network.reply->request().rawHeader("Range"), QByteArray("bytes=65536-"));
        network.reply->announceLength(patch.size());
        network.reply->push(patch.left(32768));
        QCOMPARE(more.updateProgress(), 25);
        network.reply->push(patch.mid(32768));
        network.reply->complete(200);
        QCOMPARE(more.updateProgress(), 101);
        QFile report(data.filePath("report.txt"));
        QVERIFY(log.save(report.fileName()));
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto lines = report.readAll();
        QVERIFY(lines.contains("stage=patch source=cnb event=switch"));
        QVERIFY(lines.contains("stage=patch source=github event=restart"));
        QVERIFY(lines.contains("reason=range-ignored offset=65536 totalMs="));
        QVERIFY(lines.contains("stage=patch source=github event=downloaded"));
        QVERIFY(!lines.contains("reason=resume"));
    }

    void resumeAcrossHosts_data()
    {
        QTest::addColumn<QByteArray>("range");
        QTest::addColumn<int>("length");
        QTest::addColumn<bool>("corrupt");
        QTest::addColumn<bool>("success");
        const QByteArray valid("bytes 65536-131071/131072");
        QTest::newRow("partial") << valid << 65536 << false << true;
        QTest::newRow("chunked") << valid << -1 << false << true;
        QTest::newRow("missing") << QByteArray() << 65536 << false << false;
        QTest::newRow("start") << QByteArray("bytes 65535-131071/131072") << 65536 << false << false;
        QTest::newRow("end") << QByteArray("bytes 65536-131070/131072") << 65536 << false << false;
        QTest::newRow("total") << QByteArray("bytes 65536-131071/131073") << 65536 << false << false;
        QTest::newRow("length") << valid << 131072 << false << false;
        QTest::newRow("digest") << valid << 65536 << true << false;
    }

    void resumeAcrossHosts()
    {
        QFETCH(QByteArray, range);
        QFETCH(int, length);
        QFETCH(bool, corrupt);
        QFETCH(bool, success);
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.0");
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setLogExport(log, [](const QString &) { return QString(); });
        more.setApplicationVersion("0.8.0");
        more.watchSessions([] { return true; });
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        const QByteArray prefix(65536, 'a'), tail(65536, 'b');
        more.request("checkUpdates");
        network.reply->complete(503);
        network.mirror->push(releaseWithFiles(prefix + tail));
        network.mirror->complete(200);
        more.request("installUpdate");
        network.reply->push(prefix);
        if (success) QTest::qSleep(15); // Distinguish the total from the final request.
        network.reply->complete(0, QNetworkReply::RemoteHostClosedError);
        QCOMPARE(more.updateProgress(), 50);
        QVERIFY(network.mirror->url().path().endsWith("-Patch.exe"));
        QCOMPARE(network.mirror->request().rawHeader("Range"), QByteArray("bytes=65536-"));
        network.mirror->redirect(QUrl("https://asset.cnb.cool/file?private-fixture"));
        QCOMPARE(network.mirror->request().rawHeader("Range"), QByteArray("bytes=65536-"));
        auto *reply = network.mirror;
        reply->response(206, range);
        if (length >= 0) reply->announceLength(length);
        reply->push(tail.left(32768));
        if (success) QCOMPARE(more.updateProgress(), 75);
        if (!reply->aborted) {
            reply->push(corrupt ? prefix.mid(32768) : tail.mid(32768));
            reply->complete(206);
        }
        QCOMPARE(more.updateProgress(), success ? 101 : -1);
        QCOMPARE(network.requests, 6);
        QFile report(data.filePath("report.txt"));
        QVERIFY(log.save(report.fileName()));
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto lines = report.readAll();
        QVERIFY(lines.contains("stage=manifest source=github event=switch elapsedMs="));
        QVERIFY(lines.contains("stage=manifest source=cnb event=selected elapsedMs="));
        QVERIFY(lines.contains("stage=patch source=github event=selected elapsedMs="));
        QVERIFY(lines.contains("stage=patch source=github event=switch elapsedMs="));
        QVERIFY(lines.contains("reason=network offset=65536"));
        QCOMPARE(lines.count("event=downloaded"), success ? 1 : 0);
        if (success) {
            QVERIFY(lines.contains("reason=resume offset=65536"));
            const auto completed = QRegularExpression(
                "stage=patch source=cnb event=downloaded elapsedMs=([0-9]+) reason=verified offset=131072 totalMs=([0-9]+)")
                .match(QString::fromUtf8(lines));
            QVERIFY(completed.hasMatch());
            QVERIFY(completed.captured(2).toLongLong() > completed.captured(1).toLongLong());
        }
        if (corrupt) QVERIFY(lines.contains("reason=digest offset=131072 totalMs="));
        QVERIFY(!lines.contains("private-fixture"));
    }

    void mirrorDownload_data()
    {
        QTest::addColumn<bool>("manifestFailed");
        QTest::addColumn<bool>("full");
        QTest::newRow("github-unreachable") << true << false;
        QTest::newRow("interrupted-github-patch") << false << false;
        QTest::newRow("interrupted-github-setup") << false << true;
    }

    void mirrorDownload()
    {
        QFETCH(bool, manifestFailed);
        QFETCH(bool, full);
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.4");
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setLogExport(log, [](const QString &) { return QString(); });
        more.setApplicationVersion(full ? "0.8.1" : "0.8.0");
        more.watchSessions([] { return true; });
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        QSignalSpy notices(&more, &AuroraMore::notice);
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        more.request("checkUpdates");
        if (manifestFailed) {
            network.reply->push("partial");
            network.reply->complete(0, QNetworkReply::HostNotFoundError);
            network.mirror->redirect(QUrl("https://asset.cnb.cool/latest.json?test=1"));
            QCOMPARE(network.mirror->url().host(), QString("asset.cnb.cool"));
        }
        (manifestFailed ? network.mirror : network.reply)->push(releaseWithFiles());
        (manifestFailed ? network.mirror : network.reply)->complete(200);
        QCOMPARE(details.size(), 1);
        more.request("installUpdate");
        if (!manifestFailed) {
            network.reply->redirect(QUrl("https://release-assets.githubusercontent.com/asset"));
            QCOMPARE(network.reply->url().host(), QString("release-assets.githubusercontent.com"));
            network.reply->push("xx");
            network.reply->complete(0, QNetworkReply::RemoteHostClosedError);
        }
        QCOMPARE(more.updateProgress(), 0);
        const QString base = "https://cnb.cool/Aurora_CNB/Aurora/-/releases/download/v0.9.0/";
        QCOMPARE(network.mirror->url(), QUrl(base + (full ? "Aurora-0.9.0-Setup.exe" : "Aurora-0.8.0-to-0.9.0-Patch.exe")));
        network.mirror->redirect(QUrl("https://asset.cnb.cool/download?test=2"));
        QCOMPARE(network.mirror->url().host(), QString("asset.cnb.cool"));
        network.mirror->push(full ? "complete" : "delta");
        network.mirror->complete(200);
        QCOMPARE(more.updateProgress(), 101);
        QVERIFY(notices.isEmpty());
        QFile report(data.filePath("report.txt"));
        QVERIFY(log.save(report.fileName()));
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto lines = report.readAll();
        QVERIFY(lines.contains(full ? "stage=setup source=cnb event=downloaded" :
                                      "stage=patch source=cnb event=downloaded"));
        QVERIFY(!lines.contains("test=2"));
    }

    void rejectMirrorRedirects()
    {
        for (const auto target : {"http://asset.cnb.cool/file", "https://asset.cnb.cool.invalid/file",
                                  "https://user@asset.cnb.cool/file", "https://asset.cnb.cool:444/file",
                                  "https://cnb.cool/other/repo", "https://github.com/file"}) {
            OfflineNetwork network;
            AuroraMore more(network, fakeOpen);
            more.setApplicationVersion("0.8.0");
            QSignalSpy notices(&more, &AuroraMore::notice);
            more.request("checkUpdates");
            network.reply->complete(503);
            network.mirror->redirect(QUrl(target));
            QCOMPARE(network.requests, 2);
            QCOMPARE(notices.size(), 1);
            QVERIFY(!more.checking());
        }
    }

    void mirrorRedirectLoop()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.request("checkUpdates");
        network.reply->complete(503);
        for (int i = 0; i < 6; ++i) {
            QVERIFY(notices.isEmpty());
            network.mirror->redirect(QUrl("https://asset.cnb.cool/loop"));
        }
        QCOMPARE(network.requests, 7);
        QCOMPARE(notices.size(), 1);
        QVERIFY(!more.checking());
    }

    void mirrorTimeoutAndIntegrity()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.request("checkUpdates");
        network.reply->push(releaseWithFiles());
        network.reply->complete(200);
        more.request("installUpdate");
        QCOMPARE(network.requests, 4);
        QCOMPARE(network.mirror->url().host(), QString("cnb.cool"));
        QVERIFY(notices.isEmpty());
        network.mirror->push("wrong");
        network.mirror->complete(200);
        QCOMPARE(network.requests, 4);
        QCOMPARE(notices.size(), 1);
        QCOMPARE(more.updateProgress(), -1);
    }

    void mismatchRetriesOnlyApprovedFull()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        more.setInstaller([](const QString &,const QByteArray &,const QByteArray &){return false;});
        more.startChecks(QCryptographicHash::hash("complete", QCryptographicHash::Sha256).toHex());
        QTRY_COMPARE(network.requests, 2);
        network.reply->push(releaseWithFiles());
        network.reply->complete(200);
        QCOMPARE(details.count(), 0);
        QVERIFY(network.reply->url().path().endsWith("Aurora-0.9.0-Setup.exe"));
        network.reply->push("tampered");
        network.reply->complete(200);
        QCOMPARE(network.requests, 4);
        QCOMPARE(more.updateProgress(), -1);
    }

    void automaticReminderOncePerVersion()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("updates.ini");
        for (int attempt = 0; attempt < 2; ++attempt) {
            OfflineNetwork network;
            AuroraMore more(network, fakeOpen);
            more.setApplicationVersion("0.8.1");
            bool foreground = false;
            more.setReminderContext(path, [&] { return foreground; });
            QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
            more.startChecks({}, 0);
            QTRY_COMPARE(network.requests, 2);
            network.reply->push(releaseWithFiles());
            network.reply->complete(200);
            QVERIFY(more.updateAvailable());
            QCOMPARE(details.count(), 0);
            foreground = true;
            if (attempt == 0) QTRY_COMPARE(details.count(), 1);
            else QTest::qWait(1700);
            QCOMPARE(details.count(), attempt == 0 ? 1 : 0);
            more.request("openUpdate");
            QCOMPARE(details.count(), attempt == 0 ? 2 : 1);
            QCOMPARE(network.requests, 2);
            more.request("checkUpdates");
            network.reply->push(releaseWithFiles());
            network.reply->complete(200);
            QCOMPARE(details.count(), attempt == 0 ? 3 : 2);
        }
    }

    void nativeBadgeAndIdleReminder()
    {
        QTemporaryDir dir;
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.1");
        bool busy = true;
        more.watchSessions([&] { return busy; });
        more.setReminderContext(dir.filePath("updates.ini"), [] { return true; });
        static int probes, opened;
        probes = opened = 0;
        more.setNativeUpdateCheck([] { ++opened; return true; }, [] { ++probes; return true; });
        more.startChecks({}, 0);
        QTest::qWait(50);
        QCOMPARE(probes, 0);
        busy = false;
        QTRY_COMPARE_WITH_TIMEOUT(probes, 1, 6200);
        QCOMPARE(network.requests, 0);
        busy = true;
        more.nativeUpdateAvailable("0.8.2");
        QVERIFY(more.updateAvailable());
        QCOMPARE(opened, 0);
        busy = false;
        QTRY_COMPARE(opened, 1);
        more.nativeUpdateAvailable("0.8.2", true);
        more.nativeUpdateAvailable("0.8.2");
        QCOMPARE(opened, 1);
        more.request("openUpdate");
        QCOMPARE(opened, 2);
        more.nativeUpdateAvailable("0.8.3");
        QCOMPARE(opened, 3);
        more.nativeUpdateAvailable({});
        QVERIFY(!more.updateAvailable());
    }

    void installedClientIgnoresMissingInstaller()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.1");
        more.setInstaller([](const QString &, const QByteArray &, const QByteArray &) { return false; });
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        more.startChecks({}, 0);
        QTRY_COMPARE(network.requests, 2);
        network.reply->push(release("v0.8.2"));
        network.reply->complete(200);
        QCOMPARE(network.requests, 2);
        network.mirror->push(release("v0.8.2"));
        network.mirror->complete(200);
        QVERIFY(!more.checking());
        QVERIFY(!more.updateAvailable());
        QVERIFY(details.isEmpty());
    }

    void withoutReminderContextDiscoveryOnlySetsBadge()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        QSignalSpy details(&more, &AuroraMore::showUpdateDetails);
        QSignalSpy notices(&more, &AuroraMore::notice);
        more.startChecks({}, 0);
        QTRY_COMPARE(network.requests, 2);
        network.reply->push(releaseWithFiles());
        network.reply->complete(200);
        QVERIFY(more.updateAvailable());
        QVERIFY(details.isEmpty() && notices.isEmpty());
        more.request("openUpdate");
        QCOMPARE(details.size(), 1);
        QCOMPARE(network.requests, 2);
        more.request("checkUpdates");
        network.reply->push(release("v0.8.0"));
        network.reply->complete(200);
        QVERIFY(!more.updateAvailable());
        QCOMPARE(notices.size(), 1);
    }

    void portableUsesReleasePage()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0");
        more.request("checkUpdates");
        network.reply->push(releaseWithFiles());
        network.reply->complete(200);
        QVERIFY(!more.canInstallUpdate());
        more.request("installUpdate");
        QCOMPARE(openedUrls, QList<QUrl>{QUrl("https://github.com/blowingwind05/Aurora/releases/latest")});
        QCOMPARE(network.requests, 2);
    }

    void sizeLimit()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0.0");
        QSignalSpy notices(&more, &AuroraMore::notice);

        auto exact = release("0.8");
        exact.append(QByteArray(responseLimit - exact.size(), ' '));
        more.request("checkUpdates");
        network.reply->announceLength(responseLimit);
        network.reply->push(exact);
        network.reply->complete(200);
        QVERIFY(!network.reply->aborted);
        QCOMPARE(notices.last().first().toString(), latest);

        more.request("checkUpdates");
        network.reply->push(exact.left(responseLimit / 2));
        network.reply->push(exact.mid(responseLimit / 2));
        QVERIFY(more.checking());
        {
            auto primary = network.reply;
            primary->push(" ");
            QVERIFY(primary->aborted);
            QVERIFY(more.checking());
            network.mirror->push(QByteArray(responseLimit + 1, 32));
            QVERIFY(network.mirror->aborted);
        }
        QVERIFY(!more.checking());
        QCOMPARE(notices.last().first().toString(), networkError);

        more.request("checkUpdates");
        {
            auto primary = network.reply;
            primary->announceLength(responseLimit + 1);
            QVERIFY(primary->aborted);
            QVERIFY(more.checking());
            network.mirror->announceLength(responseLimit + 1);
            QVERIFY(network.mirror->aborted);
        }
        QVERIFY(!more.checking());
        QCOMPARE(notices.size(), 3);
        QCOMPARE(notices.last().first().toString(), networkError);
    }

    void deadlineCoversStreamingResponse()
    {
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion("0.8.0.0");
        QSignalSpy notices(&more, &AuroraMore::notice);
        QElapsedTimer elapsed;
        elapsed.start();
        more.request("checkUpdates");
        network.reply->push("{");
        QTRY_COMPARE_WITH_TIMEOUT(network.requests, 2, 4500);
        QVERIFY(notices.isEmpty());
        network.mirror->push("{");
        QTRY_COMPARE_WITH_TIMEOUT(notices.size(), 1, 9500);
        QVERIFY(elapsed.elapsed() >= 4500 && elapsed.elapsed() < 7500);
        QVERIFY(!more.checking());
        QCOMPARE(notices.first().first().toString(), QStringLiteral("检查更新超时，请重试。"));
        more.request("checkUpdates");
        QCOMPARE(network.requests, 4);
        network.reply->push(release("0.8"));
        network.reply->complete(200);
        QCOMPARE(notices.last().first().toString(), latest);
    }

    void liveWindow()
    {
        OfflineBridge bridge;
        OfflineNetwork network;
        AuroraMore more(network, fakeOpen);
        more.setApplicationVersion(bridge.state().value("applicationVersion").toString());
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("auroraBridge", &bridge);
        engine.rootContext()->setContextProperty("auroraMore", &more);
        engine.load(QUrl::fromLocalFile(QStringLiteral(MORE_MAIN_QML)));
        QCOMPARE(engine.rootObjects().size(), 1);
        auto *window = engine.rootObjects().first();
        QCOMPARE(window->property("moreVersion").toString(), QStringLiteral("版本 0.8.0"));
        QCOMPARE(window->property("moreFeedbackAddress").toString(), more.feedbackAddress());

        auto *button = window->findChild<QObject *>("navMore");
        auto *menu = window->findChild<QObject *>("sidebarMenu");
        auto *update = window->findChild<QObject *>("checkUpdates");
        auto *spinner = window->findChild<QObject *>("updateRing");
        auto *notice = window->findChild<QObject *>("moreNotice");
        auto *source = window->findChild<QObject *>("moreSourceMenu");
        auto *exportLogs = window->findChild<QObject *>("exportLogs");
        QVERIFY(button && menu && update && spinner && notice && source && exportLogs);
        QTemporaryDir data;
        QVERIFY(data.isValid());
        DesktopLog log;
        log.start(data.path(), "0.8.0");
        QString destination;
        more.setLogExport(log, [&](const QString &name) { return destination = data.filePath(name); });
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_VERIFY(menu->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(exportLogs, "triggered"));
        QTRY_VERIFY(!menu->property("opened").toBool());
        QVERIFY(QFileInfo::exists(destination));
        QCOMPARE(window->property("moreNoticeText").toString(), QStringLiteral("日志已导出"));
        QVERIFY(notice->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
        QTRY_VERIFY(menu->property("opened").toBool());
        QVERIFY(QMetaObject::invokeMethod(update, "clicked"));
        QVERIFY(QMetaObject::invokeMethod(update, "clicked"));
        QCOMPARE(network.requests, 2);
        QCOMPARE(update->property("text").toString(), QStringLiteral("正在检查…"));
        QVERIFY(!update->property("enabled").toBool());
        QVERIFY(spinner->property("visible").toBool());

        network.reply->push(release("v0.9.0"));
        network.reply->complete(200);
        QTRY_VERIFY(!menu->property("opened").toBool());
        QCOMPARE(update->property("text").toString(), QStringLiteral("检查更新"));
        QVERIFY(update->property("enabled").toBool());
        QVERIFY(!spinner->property("visible").toBool());
        QCOMPARE(more.updateVersion(), QStringLiteral("0.9.0"));
        auto *details = window->findChild<QObject *>("updateDetails");
        QVERIFY(details);
        QTRY_VERIFY(details->property("visible").toBool());
        QVERIFY(QMetaObject::invokeMethod(details, "close"));
        QVERIFY(QMetaObject::invokeMethod(source, "triggered"));
        QCOMPARE(openedUrls.size(), 1);
        QCOMPARE(openedUrls.first(), QUrl("https://github.com/blowingwind05/Aurora"));
        QVERIFY(bridge.requests.isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!notice->property("visible").toBool(), 3800);
    }
};

} // namespace

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    qputenv("QML_DISABLE_DISK_CACHE", "1");
    QGuiApplication app(argc, argv);
    qInfo() << "Qt runtime:" << qVersion() << "TLS backend:" << QSslSocket::sslLibraryVersionString();
    MoreTests suite;
    return QTest::qExec(&suite, argc, argv);
}

#include "MoreTests.moc"
