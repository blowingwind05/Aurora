// SPDX-License-Identifier: GPL-3.0-only
#include "../app/backend/aurora-startup.h"
#include <cassert>
#include <QStringList>

using AuroraStartup::Result;

int main()
{
    const QString id = "a2519288-e7d1-44b0-b172-79128ba6229a";
    const QString other = "6919e7e7-2428-44b8-a06d-a244c4877850";
    const QString ok = "<root status_code=\"200\"><uniqueid>" + id + "</uniqueid><PairStatus>1</PairStatus></root>";
    const QString expired = QString(ok).replace(">1<", ">0<");
    const QString probing = QString(ok).replace("</root>", "<AuroraEncoderStatus>probing</AuroraEncoderStatus></root>");
    const QString refused = "<root status_code=\"401\" query=\"/serverinfo\" "
        "status_message=\"The client is not authorized. Certificate verification failed.\"/>";
    auto run = [&](QStringList replies, Result expected, bool bound = false, QString relay = {}) {
        QString info;
        int calls = 0, waits = 0;
        const auto result = AuroraStartup::check(info, id, relay, bound,
            [&] { assert(calls < replies.size()); return replies.at(calls++); },
            [&] { ++waits; return true; });
        assert(result == expected && calls == replies.size());
        assert(waits == (calls ? calls - 1 : 0));
        if (calls) assert(info == replies.last());
    };
    run({ok}, Result::Ready);
    run({QString(ok).replace("<uniqueid>", "<modes><mode/></modes><uniqueid>")}, Result::Ready);
    run({QString(expired).replace("<uniqueid>", "<nested><uniqueid>").replace("</uniqueid>", "</uniqueid></nested>")}, Result::Failed);
    run({QString(expired).replace("</root>", "<PairStatus>1</PairStatus></root>")}, Result::Failed);
    run({ok}, Result::Ready, true, id);
    run({expired}, Result::Expired);
    run({QString(expired).replace(id, other)}, Result::Failed, true);
    run({QString(expired).replace("</root>", "<uniqueid>other</uniqueid></root>")}, Result::Failed);
    run({QString(expired).chopped(2)}, Result::Failed);
    run({QString(expired).replace(">0<", "><")}, Result::Failed);
    run({}, Result::Failed, true, other);
    run({refused}, Result::Failed);
    run({refused}, Result::Expired, true);
    run({QString(refused).replace("/>", "><uniqueid>" + other + "</uniqueid></root>")}, Result::Failed, true);
    run({QString(refused).replace("/serverinfo", "/launch")}, Result::Failed, true);
    run({"<root status_code=\"401\"/>"}, Result::Failed, true);
    run({probing, ok}, Result::Ready);
    run({probing, refused}, Result::Expired);
    run({probing, QString(expired).replace(id, other)}, Result::Failed);
    run({probing, probing, probing, probing, probing}, Result::Failed);
    const auto desktop = QString(ok).replace("</root>",
        "<hostname>Fixture</hostname><appversion>7.1.431.-1</appversion>"
        "<AuroraDesktopAppId>37</AuroraDesktopAppId><AuroraRtspBatch>1</AuroraRtspBatch></root>");
    AuroraStartup::Hints hints;
    auto parse = [&](const QString& reply) {
        QString xml;
        return AuroraStartup::check(xml, id, {}, false, [&] { return reply; }, [] { return false; }, &hints);
    };
    assert(parse(desktop) == Result::Ready && hints.desktopAppId == 37 && hints.rtspBatch);
    assert(parse(ok) == Result::Ready && !hints.desktopAppId && !hints.rtspBatch);
    for (const QString invalid : {"0", "037", "-1", "2147483648", "3x"}) {
        assert(parse(QString(desktop).replace(">37<", ">" + invalid + "<")) == Result::Ready);
        assert(!hints.desktopAppId && hints.rtspBatch);
    }
    assert(parse(QString(desktop).replace("Batch>1", "Batch>2")) == Result::Ready && !hints.rtspBatch);
    assert(parse(QString(desktop).replace(id, other)) == Result::Failed && !hints.desktopAppId && !hints.rtspBatch);
    assert(parse(QString(desktop).replace("PairStatus>1", "PairStatus>0")) == Result::Expired && !hints.desktopAppId);

    // A TLS exception must propagate to the ordinary failure handler, even
    // when its local status code happens to be 401.
    QString info;
    assert(AuroraStartup::check(info, id, {}, true, [&] { return probing; }, [] { return false; }) == Result::Failed);
    try {
        AuroraStartup::check(info, id, {}, true, []() -> QString { throw 401; }, [] { return true; });
        assert(false);
    } catch (int code) {
        assert(code == 401);
    }
}
