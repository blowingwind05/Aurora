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
        if (request.hasRawHeader("Range")) {
            assert(request.rawHeader("Accept-Encoding") == "identity");
            assert(request.rawHeader("Range") == "bytes=0-65535");
            if (body.startsWith("200:")) {
                body.remove(0, 4);
                setRawHeader("Content-Length", "80000");
            } else {
                setAttribute(QNetworkRequest::HttpStatusCodeAttribute, 206);
                setRawHeader("Content-Range", body.startsWith("bad:") ? "bytes 1-65536/80000"
                                                                     : "bytes 0-65535/80000");
                if (body.startsWith("html:"))
                    setRawHeader("Content-Type", "text/html");
            }
        }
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
    // Optional public range smoke test. No feed lookup, installation or disk cache.
    if (argc == 2 && QByteArray(argv[1]) == "--live-083") {
        QNetworkAccessManager network;
        for (const QString arch : {QString("arm64"), QString("x64")}) {
            for (bool delta : {false, true}) {
                const bool arm = arch == "arm64";
                const int length = delta ? (arm ? 279518 : 295266) : (arm ? 110161806 : 113773414);
                const QString filename = delta ? "0.8.2-to-0.8.3-macOS-" + arch + ".delta"
                                               : "0.8.3-macOS-" + arch + ".dmg";
                auto item = package(releaseBase(false) + "v0.8.3/Aurora-" + filename,
                                    arch, "0.8.3", "0.8.2", length, delta);
                assert(item);
                QEventLoop loop;
                bool passed = false;
                new PackageRace(network, item, [&](bool) { loop.quit(); }, 15000,
                                [&](auto stage, auto source, auto event, qint64 ms, auto reason, qint64) {
                    qInfo() << arch << stage << source << event << ms << reason;
                    if (!qstrcmp(reason, "range"))
                        passed = true;
                });
                loop.exec();
                if (!passed)
                    return 2;
            }
        }
        return 0;
    }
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
        const auto full = package(releaseBase(false) + "v0.8.3/Aurora-0.8.3-macOS-" + arch + ".dmg",
                                  arch, "0.8.3", "0.8.2", 80000, false);
        const auto patch = package(releaseBase(true) + "v0.8.3/Aurora-0.8.2-to-0.8.3-macOS-" + arch + ".delta",
                                   arch, "0.8.3", "0.8.2", 80000, true);
        assert(full && patch && patch.delta && patch.cnb && !full.delta && !full.cnb);
        assert(!package(patch.url(true), arch, "0.8.3", "0.8.1", 80000, true));
        assert(!package(full.url(true), arch, "0.8.3", "0.8.2", 80000, true));
        assert(!package(full.url(true) + "?key=x", arch, "0.8.3", "0.8.2", 80000, false));
        assert(!package(full.url(true), arch, "0.8.4", "0.8.2", 80000, false));
        assert(!package(full.url(true), arch, "0.8.3", "0.8.2", 0, false));
        for (bool first : {true, false}) {
            for (auto offered : {full, patch}) {
                DownloadPlan plan;
                plan.offered = offered;
                plan.firstCNB = first;
                assert(!plan.total.isValid());
                assert(plan.begin(offered) && plan.cnb() == first);
                assert(plan.total.isValid());
                const auto started = plan.total;
                if (offered.delta) {
                    assert(!plan.failed(patch, true, true));
                    assert(plan.begin(full) && plan.cnb() != first);
                }
                const bool previous = plan.cnb();
                assert(!plan.failed(full, false, true) && !plan.retry());
                assert(!plan.failed(full, true, false) && !plan.retry());
                assert(!plan.failed(patch, true, true) && !plan.retry());
                assert(plan.failed(full, true, true) && plan.retry());
                assert(plan.begin(offered) && plan.cnb() != first);
                assert(plan.begin(full) && plan.cnb() != previous);
                assert(plan.total == started);
                assert(!plan.failed(full, true, true) && !plan.retry());
            }
        }
        {
            Network network;
            network.responses = {"timeout", "timeout"};
            auto *pending = new PackageRace(network, patch, [](bool) { assert(false); });
            pending->cancel();
            assert(network.aborted.size() == 2);
        }
        auto race = [&](Package target, QByteArray gh, QByteArray mirrorBody, bool expected) {
            Network network;
            network.responses = {gh, mirrorBody};
            QEventLoop loop;
            int calls = 0;
            int selections = 0;
            new PackageRace(network, target, [&](bool winner) {
                ++calls;
                assert(winner == expected);
                loop.quit();
            }, 100, [&](auto kind, auto origin, auto event, qint64 ms, auto reason, qint64 totalMs) {
                assert(totalMs == -1);
                assert(!qstrcmp(kind, stage(target.delta)) && ms >= 0 && reason);
                if (!qstrcmp(event, "selected")) {
                    assert(!qstrcmp(origin, source(expected)));
                    ++selections;
                }
            });
            assert(network.urls == QStringList({target.url(false), target.url(true)}));
            QTimer::singleShot(1000, &loop, &QEventLoop::quit);
            loop.exec();
            assert(calls == 1 && selections == 1);
            if (gh == "timeout" || mirrorBody == "timeout")
                assert(!network.aborted.isEmpty());
        };
        const QByteArray bytes(prefixSize, 'x');
        race(full, "slow:" + bytes, "https://asset.cnb.cool/assets/file\n" + bytes, true);
        race(patch, "https://release-assets.githubusercontent.com/file\n" + bytes, "timeout", false);
        race(patch, bytes.left(prefixSize - 1), "slow:" + bytes, true);
        race(full, "bad:" + bytes, "slow:" + bytes, true);
        race(full, "html:" + bytes, "200:" + bytes, true);
        race(patch, "https://evil.org/file\n" + bytes, bytes, true);
        race(patch, "timeout", "timeout", true);
        race(full, "short", "short", false);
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
