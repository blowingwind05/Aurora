// SPDX-License-Identifier: GPL-3.0-only
// Compile with Qt Core + Network. Pass the repository root as argv[1].
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../app/src/platform/MacUpdateSources.h"
#include <QCoreApplication>
#include <QFile>
#include <cassert>
#include <cstring>

class Reply final : public QNetworkReply {
    QByteArray body;
    QStringList &aborted;
public:
    Reply(const QNetworkRequest &request, QByteArray content, QStringList &aborted, QObject *parent)
        : QNetworkReply(parent), body(content), aborted(aborted)
    {
        setUrl(request.url());
        open(ReadOnly | Unbuffered);
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 200);
        if (body != "timeout")
            QTimer::singleShot(body.startsWith("slow:") ? 30 : 0, this, [this] {
                if (isFinished())
                    return;
                if (body.startsWith("slow:"))
                    body.remove(0, 5);
                if (body.startsWith("https://")) {
                    const auto redirect = QUrl::fromEncoded(body.left(body.indexOf('\n')));
                    body.remove(0, body.indexOf('\n') + 1);
                    bool allowed = false;
                    const auto connection = connect(this, &QNetworkReply::redirectAllowed,
                                                    this, [&] { allowed = true; });
                    emit redirected(redirect);
                    disconnect(connection);
                    if (isFinished())
                        return;
                    assert(allowed);
                    setUrl(redirect);
                }
                emit readyRead();
                if (!isFinished()) {
                    setFinished(true);
                    emit finished();
                }
            });
    }
    void abort() override
    {
        assert(!isFinished());
        aborted << url().toString();
        setError(OperationCanceledError, "aborted");
        setFinished(true);
        emit finished();
    }
    qint64 bytesAvailable() const override { return body.size(); }
    qint64 readData(char *buffer, qint64 limit) override
    {
        const auto count = qMin<qint64>(body.size(), limit);
        std::memcpy(buffer, body.constData(), count);
        body.remove(0, count);
        return count;
    }
};

class Network final : public QNetworkAccessManager {
public:
    QList<QByteArray> responses;
    QStringList urls, aborted;
    QNetworkReply *createRequest(Operation op, const QNetworkRequest &request, QIODevice *) override
    {
        assert(op == GetOperation && !responses.isEmpty());
        urls << request.url().toString();
        return new Reply(request, responses.takeFirst(), aborted, this);
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    using namespace MacUpdate;
    assert(argc == 2);
    assert(trustedRedirect(QUrl("https://asset.cnb.cool/assets/t/test"), true));
    for (const auto url : {"http://cnb.cool/a", "https://cnb.cool.evil.org/a",
                           "https://user@cnb.cool/a", "https://cnb.cool:8080/a"})
        assert(!trustedRedirect(QUrl(url), true));
    for (const QString arch : {QString("arm64"), QString("x64")}) {
        QFile file(QString::fromLocal8Bit(argv[1]) + "/updates/macos-" + arch + ".xml");
        if (!file.open(QIODevice::ReadOnly))
            return 1;
        const auto github = file.readAll();
        const auto cnb = QByteArray(github).replace("github.com/blowingwind05/Aurora/",
                                                    "cnb.cool/Aurora_CNB/Aurora/-/");
        assert(usable(github, arch, false) && usable(cnb, arch, true));
        assert(!usable(github, arch, true));
        assert(!usable(cnb, arch == "arm64" ? "x64" : "arm64", true));
        assert(!usable(QByteArray(cnb).replace("edSignature", "unsigned"), arch, true));
        assert(!usable(QByteArray(cnb).replace("length=", "missing="), arch, true));
        assert(!usable(QByteArray(cnb).replace("cnb.cool", "cnb.cool.evil.org"), arch, true));
        assert(!usable(QByteArray(cnb).replace("</channel>", "<item/></channel>"), arch, true));
        assert(!usable(QByteArray(cnb).replace("length=\"", "length=\"-"), arch, true));
        assert(!usable(QByteArray(cnb).replace("edSignature=\"", "edSignature=\"!"), arch, true));
        assert(!usable(QByteArray(cnb).replace("enclosure ", "sparkle:enclosure "), arch, true));
        auto check = [&](QList<QByteArray> inputs, QString expected, QStringList cancelled = {}, int budget = selectionTimeoutMs) {
            Network network;
            network.responses = inputs;
            QEventLoop loop;
            int calls = 0;
            selectFeed(network, arch, [&](QString actual) {
                ++calls;
                assert(actual == expected);
                loop.quit();
            }, budget);
            assert(network.responses.isEmpty());
            assert(network.urls == QStringList({feed(arch, false), feed(arch, true)}));
            QTimer::singleShot(1500, &loop, &QEventLoop::quit);
            loop.exec();
            if (calls != 1 || network.aborted != cancelled)
                qWarning() << calls << network.aborted << cancelled;
            assert(calls == 1 && network.aborted == cancelled);
        };
        const auto primary = feed(arch, false);
        const auto mirror = feed(arch, true);
        check({github, "timeout"}, primary, {mirror});
        check({"timeout", cnb}, mirror, {primary});
        check({"slow:" + github, cnb}, mirror, {primary});
        check({github, "slow:" + cnb}, primary, {mirror});
        check({"slow:" + github, "invalid"}, primary);
        check({"timeout", "timeout"}, {}, {primary, mirror}, 50);
        check({"invalid", "timeout"}, {}, {mirror}, 50);
        check({"<html/>", cnb}, feed(arch, true));
        check({"invalid", "https://asset.cnb.cool/assets/t/test\n" + cnb}, feed(arch, true));
        check({"invalid", "https://evil.org/test\n" + cnb}, {}, {mirror});
        check({"https://cnb.cool/other\n" + github, cnb}, mirror, {primary});
        check({QByteArray(maxFeed + 1, 'x'), cnb}, mirror, {primary});
        check({"invalid", "invalid"}, {});
    }
    qInfo("Mac update source checks passed");
}
